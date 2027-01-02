// Shared Adventure Editor runtime module (WP-AE of 0.8.0, BUG-0863).
// All addresses and layouts verified on GOG 2024 SporeApp.exe (dc04aee5); see docs/re/adventure.md#adventure-shared-editor.
#include "adv_editor.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <unordered_map>
#include <unordered_set>

#include "adv_editor_logic.h"
#include "adventure_logic.h"
#include "call_guard.h"
#include "fixes.h"
#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "net/protocol.h"
#include "sporekit_game.hpp"
#include "world.h"
#include "modsdk_hooks.h"

namespace adv_editor {

// ---------------- COOP_FIX switches ----------------
static bool g_shared_editor_fix = true;
COOP_FIX("adventure.shared_editor", "BUG-0863", g_shared_editor_fix,
         "adventure: shared Adventure Editor (leader-authoritative placements, transforms, acts, captain, leases, per-player Undo/Redo)");

static bool g_editor_full_fix = true;
COOP_FIX("adventure.editor_full", "BUG-1653 BUG-1671", g_editor_full_fix,
         "adventure: sync all GA Editor subsystems (terrain/paint/colors/flora/music, acts/goals/cast/dialogue/waypoints/metadata, Test Play) and guest-to-guest editing without host");

static bool g_editor_ui_refresh_fix = true;
COOP_FIX("adv_editor.ui_refresh", "BUG-2050", g_editor_ui_refresh_fix,
         "adventure editor: refresh top act tab strip and captain selector UI immediately after remote AddAct, DeleteAct, and SetCaptainAsset");

// ---------------- Verified GOG 2024 Layout Constants ----------------
constexpr uintptr_t kResCaptainOff = 0x130;
constexpr uintptr_t kResLockCaptainOff = 0x14C;
constexpr uintptr_t kResActsBeginOff = 0x23C;
constexpr uintptr_t kResActsEndOff = 0x240;
constexpr uintptr_t kActStride = 0x534;
constexpr uintptr_t kResClassesBeginOff = 0x2BF4;
constexpr uintptr_t kResClassesEndOff = 0x2BF8;
constexpr uintptr_t kClassEntryStride = 0x27E8;
constexpr uintptr_t kClassEntryBodyOff = 0x08;
constexpr uintptr_t kResMarkerPoolBeginOff = 0x2C10;
constexpr uintptr_t kResMarkerPoolEndOff = 0x2C14;
constexpr uintptr_t kResMarkerPoolCapOff = 0x2C18;
constexpr uintptr_t kMarkerSlotStride = 0x238;
constexpr uintptr_t kMarkerSlotBodyOff = 0x04;
constexpr uint32_t kMarkerSlotFreeBit = 0x80000000u;

constexpr uintptr_t kMarkerClassOff = 0x00;
constexpr uintptr_t kMarkerPosOff = 0x04;
constexpr uintptr_t kMarkerRotOff = 0x10;
constexpr uintptr_t kMarkerScaleOff = 0x20;
constexpr uintptr_t kMarkerElevationOff = 0x220;
constexpr uintptr_t kMarkerSlotIdxOff = 0x228;

// cScenarioData +0x4C (mName), +0x5C (mDescription), +0x6C (mTags): eastl::string16 {beg, end, cap}.
constexpr uintptr_t kDataMetaNameOff = 0x4C;
constexpr uintptr_t kDataMetaDescOff = 0x5C;
constexpr uintptr_t kDataMetaTagsOff = 0x6C;

// cScenarioClass::mActs (verified in SporeApp.exe 0x00F45F3D / 0x00C07113):
// +0x70 begin, +0x74 end, stride 0x4E0; act row +0x00 is uint8_t mVisible.
constexpr uintptr_t kClassActsBeginOff = 0x70;
constexpr uintptr_t kClassActsEndOff = 0x74;
constexpr uintptr_t kClassActStride = 0x4E0;

constexpr double kHelloPeriodSec = 1.0;
constexpr double kLeaseRenewPeriodSec = 2.0;
constexpr double kTransformFlushIdleSec = 0.18;
constexpr double kNoticeThrottleSec = 1.5;

// ---------------- Trampolines & Function Addresses ----------------
typedef void*(SK_THISCALL* CreateMarker_t)(void* data, int class_id, const float* pos, const float* rot, float scale);
typedef void*(SK_THISCALL* CloneMarker_t)(void* data, void* src_marker);
typedef bool(SK_THISCALL* CanPlaceClass_t)(void* data, int class_id);
typedef bool(SK_THISCALL* CanCloneObject_t)(void* data, void* obj);
typedef void(SK_THISCALL* DeleteMarker_t)(void* data, void* marker);
typedef void(SK_THISCALL* SyncMarkerTransform_t)(void* data, void* marker, bool snap);
typedef int(SK_THISCALL* AddAct_t)(void* data, int insert_index);
typedef void(SK_THISCALL* DeleteAct_t)(void* data, int act_index);
typedef void(SK_THISCALL* SetCaptainAsset_t)(void* data, const uint32_t* key);
typedef void(SK_THISCALL* StartHistory_t)(void* data);
typedef void(SK_THISCALL* CommitHistory_t)(void* data);
typedef void(SK_THISCALL* EditHistoryOp_t)(void* hist);
typedef bool(SK_THISCALL* EditHistoryCan_t)(void* hist);
typedef void(SK_THISCALL* Save_t)(void* data, bool save_as);
typedef void(SK_THISCALL* TerraformCommitHistory_t)(void* tf);
typedef void(SK_THISCALL* SwitchToPlayMode_t)(void* sm, uint32_t arg1);
typedef void(SK_THISCALL* SwitchToEditMode_t)(void* sm);
typedef void(SK_THISCALL* RemoveClass_t)(void* data, int class_id);
typedef void(__cdecl* CancelHistory_t)();
typedef void(SK_THISCALL* TerraformSetPlanetTheme_t)(void* tf, const uint32_t* key, uint8_t flag);
typedef void(SK_THISCALL* TerraformSetMusic_t)(void* tf, const uint32_t* key);
typedef void(SK_THISCALL* ClearAdventure_t)(void* data);
typedef void(SK_THISCALL* SetMetaString_t)(void* iface_plus4, const uint16_t* text);

static CreateMarker_t o_CreateMarker;
static CloneMarker_t o_CloneMarker;
static CanPlaceClass_t o_CanPlaceClass;
static CanCloneObject_t o_CanCloneObject;
static DeleteMarker_t o_DeleteMarker;
static SyncMarkerTransform_t o_SyncMarkerTransform;
static AddAct_t o_AddAct;
static DeleteAct_t o_DeleteAct;
static SetCaptainAsset_t o_SetCaptainAsset;
static StartHistory_t o_StartHistory;
static CommitHistory_t o_CommitHistory;
static CancelHistory_t o_CancelHistory;
static EditHistoryOp_t o_Undo;
static EditHistoryOp_t o_Redo;
static EditHistoryCan_t o_CanUndo;
static EditHistoryCan_t o_CanRedo;
static Save_t o_Save;
static TerraformCommitHistory_t o_TerraformCommitHistory;
static SwitchToPlayMode_t o_SwitchToPlayMode;
static SwitchToEditMode_t o_SwitchToEditMode;
static RemoveClass_t o_RemoveClass;
static TerraformSetPlanetTheme_t o_TerraformSetPlanetTheme;
static TerraformSetMusic_t o_TerraformSetMusic;
static ClearAdventure_t o_ClearAdventure;
static SetMetaString_t o_SetName;
static SetMetaString_t o_SetDesc;
static SetMetaString_t o_SetTags;

static uintptr_t a_ScenarioModePtr;
static uintptr_t a_ScenarioLoaderState;
static uintptr_t a_SwitchToEditMode;
static uintptr_t a_ScenarioRequestReset;
static uintptr_t a_StateManagerGet;
static uintptr_t a_GetEditAct;
static uintptr_t a_SetEditAct;
static uintptr_t a_GetNumActs;
static uintptr_t a_GetClass;
static uintptr_t a_CreateClass;
static uintptr_t a_CanSave;
static uintptr_t a_EditHistorySingleton;
// Verified EP1 SporeApp.exe (dc04aee5) 0x00F3BF50 (SporeBin KillThing 0x00F3C0B0, delta -0x160):
// cdecl void() plain ret (0xF3BF7B): when [0x016065F8]==0, clears & Releases [0x016065FC] and restores [0x016065F8]=1.
constexpr uintptr_t kEp1CancelHistoryEntry = 0x00F3BF50u;
static uintptr_t a_CancelHistory;
// Verified EP1 SporeApp.exe (dc04aee5) cast class removal, theme/music/clear, PropManager parent resolution,
// non-history SetCaptainAsset return sites, and cScenarioData+0x04 UTF-16 metadata setters:
constexpr uintptr_t kEp1RemoveClass = 0x00F45480u;           // thiscall void(cScenarioData*, int class_id) ret 4 (0xF4580D)
constexpr uintptr_t kEp1TerraformSetPlanetTheme = 0x00F378E0u; // thiscall void(tf*, const uint32_t* key, uint8_t flag) ret 8 (also called by SetDefaultTheme 0x00F379C0)
constexpr uintptr_t kEp1TerraformSetMusic = 0x00F339F0u;     // thiscall void(tf*, const uint32_t* key) ret 4 (0xF33A40)
constexpr uintptr_t kEp1ClearAdventure = 0x00F44C70u;        // thiscall void(cScenarioData*) plain ret (0xF44E7D)
constexpr uintptr_t kEp1PropManagerGet = 0x0067DDF0u;        // cdecl void*() returns [0x015FD8A8]
constexpr uintptr_t kEp1PropManagerApplyParent = 0x006A3DE0u; // thiscall void(propMgr*, propList*) ret 4 (0x6A3F00)
constexpr uintptr_t kEp1PropertyListHasProperty = 0x006A2470u; // thiscall bool(propList*, uint32_t propId) ret 4 (0x6A24AB)
constexpr uintptr_t kEp1SetCaptainRetInit = 0x00ED1091u;     // caller 0x00ED108C (non-history init)
constexpr uintptr_t kEp1SetCaptainRetMode = 0x00EF1F38u;     // caller 0x00EF1F33 (non-history mode setup)
constexpr uintptr_t kEp1ScenarioDataSetName = 0x00F3CC00u;   // thiscall void(data+4, const uint16_t*) ret 4 (0xF3CC80)
constexpr uintptr_t kEp1ScenarioDataSetDesc = 0x00F3CC90u;   // thiscall void(data+4, const uint16_t*) ret 4 (0xF3CD10)
constexpr uintptr_t kEp1ScenarioDataSetTags = 0x00F3CD20u;   // thiscall void(data+4, const uint16_t*) ret 4 (0xF3CDA0)
static uintptr_t a_PropManagerGet;
static uintptr_t a_PropManagerApplyParent;
static uintptr_t a_SetCaptainRetInit;
static uintptr_t a_SetCaptainRetMode;
// P2-08: Verified EP1 SporeApp.exe (dc04aee5) UI complexity / placement / clone gates:
// CanPlaceClass (0x00F3EB30, decomp F3EC90 delta -0x160): thiscall bool(cScenarioData*, int class_id) ret 4 (0xF3EB42/0xF3EB47),
// called by UI::ApplyPlacement (0x00F0067C), Paste/Duplicate (0x00F003E8), and Palette tooltip (0x00ECFE6D).
// CanCloneObject (0x00F40D40): thiscall bool(cScenarioData*, cGameData* obj) ret 4 (0xF40D63/0xF40D68),
// called by UI::CanCloneObject (0x00EFC585) before Alt+drag CloneMarker in UI::ApplyPlacementEx (0x00F00888).
constexpr uintptr_t kEp1CanPlaceClass = 0x00F3EB30u;
constexpr uintptr_t kEp1CanCloneObject = 0x00F40D40u;
constexpr uintptr_t kEp1CanPlacePaletteRet = 0x00ECFE72u;
static uintptr_t a_CanPlacePaletteRet;
// BUG-1671 verified GOG 2024 serialization & scene rebuild addresses
static uintptr_t a_TerraformWriteProps;
static uintptr_t a_TerraformLoadProps;
static uintptr_t a_TerraformApplyChanges;
static uintptr_t a_ResourceWrite;
static uintptr_t a_ResourceRead;
static uintptr_t a_ClearScene;
static uintptr_t a_PrepareReload;
static uintptr_t a_RebuildScene;
static uintptr_t a_PostReload;
static uintptr_t a_RefreshUI;
static uintptr_t a_SelectionPtr;
static uintptr_t a_EditStatePtr;
static uintptr_t a_PropertyListCtor;
static uintptr_t a_PropertyListWrite;
static uintptr_t a_PropertyListRead;
static uintptr_t a_PropertyListHasProperty;
static uintptr_t a_PropertyListSetParent;
static uintptr_t a_MemoryStreamCtor;
static uintptr_t a_MemoryStreamSetOption;
static uintptr_t a_MemoryStreamGetData;
static uintptr_t a_FixedMemoryStreamCtor;
static uintptr_t a_UpdateModels;
static uintptr_t a_AppMessageMgrGet;
static uintptr_t a_IMessageMgrGet;

// Echo & re-entrancy guards
static bool g_applying = false;
CALL_GUARD("adv_editor.applying", g_applying);
static int g_in_create_depth = 0;
CALL_GUARD_DEPTH("adv_editor.create", g_in_create_depth);

// ---------------- Module State ----------------
static const SkHost* H;
static SkMod* M;
static Ctx C;

static double g_now = 0.0;
static uint32_t g_session_nonce = 0;
static uint32_t g_client_op_seq = 0;
static void* g_last_data = nullptr;
static wire::Key3 g_last_local_dk;
static double g_last_hello_sent = -1e9;
static double g_last_notice_at = -1e9;

static HostEditor g_host;
static GuestEditor g_guest;
static DragLeaseTracker g_drag_leases;
static SelectionLeaseTracker g_sel_leases;
static UndoRouter g_undo_router;
static uint32_t g_last_remote_blob_rev = 0;
static DeferredBlobQueue g_deferred_blobs;

// Local native binding between authoritative marker uid and native pool placementIndex (+0x228)
static std::unordered_map<uint32_t, uint32_t> g_uid_to_slot;
static std::unordered_map<uint32_t, uint32_t> g_slot_to_uid;

// Pending local UI creates on follower awaiting leader K_OP_APPLIED / K_OP_REJECT (tracks Paste moves & cancellations)
static PendingCreateTracker g_pending_local_creates;
// SGA-17: Leader marker UIDs created inside the currently open native history gesture
// (for OpExtra::cancel_create on invalid drop/paste and folding Paste transforms into 1 undo entry).
static std::unordered_set<uint32_t> g_leader_open_creates;
// SGA-17: Follower marker creates staged while Spore's native history is open (StartHistory -> CommitHistory)
// so invalid Paste/Drop sends 0 packets and valid Paste sends 1 OP_CREATE_MARKER at the final cursor transform.
struct StagedFollowerCreate {
    uint32_t slot_idx = 0;
    wire::adv_editor::OpData op;
    OpExtra extra;
};
static std::map<uint32_t, StagedFollowerCreate> g_follower_staged_creates;
// Pending guest OP_UNDO / OP_REDO requests (client_op_id -> is_undo) for rolling back g_undo_router on K_OP_REJECT
static std::unordered_map<uint32_t, bool> g_pending_undo_ops;
// Restores res+0x14C (mbLockCaptain) on Follower SetCaptainAsset denial after caller 0x00ED3ABF overwrites it to 0
static bool g_restore_lock_captain_valid = false;
static uint8_t g_restore_lock_captain_val = 0;
// Preserves Test Play session identity across Edit Mode -> Test Play -> Edit Mode transitions
static TestPlayReturnCtx g_test_play_ctx;
static bool g_exit_test_play_queued = false;

// Local transform drag tracking (batched into one gesture on CommitHistory or idle)
struct PendingTransform {
    uint32_t uid = 0;
    float pos[3] = {};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float scale = 1.f;
    float elevation = 0.f;
    double last_touch = 0.0;
    double last_preview_sent = -1e9;
    double last_lease_renew = -1e9;
};
static std::unordered_map<uint32_t, PendingTransform> g_dirty_xforms;

// Deferred outside-frame native work queue
enum class NativeJobKind : uint8_t {
    ReconcileSnapshot = 1,
    ApplyOp = 2,
    ApplyPreview = 3,
    DeleteSlot = 4,
    ApplyResourceBlob = 5,
    ApplyTerraformBlob = 6,
    EnterTestPlay = 7,
    HandleHelloSync = 8,
    SendSnapshotToPeer = 9,
    ApplyMeta = 10,
    RestoreDeletedAct = 11,
};
struct NativeJob {
    NativeJobKind kind = NativeJobKind::ApplyOp;
    wire::adv_editor::OpApplied applied;
    OpExtra op_extra;
    wire::adv_editor::DragPreview preview;
    float preview_elevation = 0.f;
    bool has_preview_elevation = false;
    wire::adv_editor::HelloSync hello;
    adv_editor_ext::AdventureMeta meta;
    uint32_t slot_idx = 0;
    uint8_t actor_id = kNoOwner;
    uint32_t session_id = 0;
    bool rebroadcast_merged = false;
    bool preserve_markers = true;
    bool force_terraform = false;
    bool has_base_rev = false;
    uint32_t base_rev = 0;
    std::vector<uint8_t> blob;
};
static std::deque<NativeJob> g_native_jobs;
static bool g_native_drain_queued = false;

// Deterministic leader election & full blob sync state (BUG-1653 / BUG-1671)
static adventure::PeerElection g_ed_election; // maintained on Host (peer 0) even outside Edit Mode
static uint8_t g_ed_leader_id = adventure::kNoLeader;
static wire::Key3 g_ed_presence_dk;
static bool g_ed_presence_active = false;
static double g_ed_last_presence = -1e9;
static uint32_t g_blob_seq = 0;
static bool g_terraform_dirty = false; // not a lab switch: tracks whether terrain/planet props changed in current draft
static void* g_last_terraform_data = nullptr;
static adv_editor_ext::MultiBlobAssembler g_blob_assembler;
static adv_editor_ext::PacedBlobQueue g_blob_out_queues;
static std::unordered_map<uint8_t, uint32_t> g_last_local_blob_crc; // follower: blob_kind -> CRC of last un-overwritten local blob
constexpr size_t kBlobPendingWindow = 64;
constexpr size_t kBlobMaxChunksPerTick = 16;

// Diagnostics counters
static uint32_t g_ops_tx = 0, g_ops_rx = 0, g_snaps_tx = 0, g_snaps_rx = 0;
static uint32_t g_previews_tx = 0, g_previews_rx = 0, g_rejects_rx = 0, g_leases_tx = 0;
static uint32_t g_blobs_tx = 0, g_blobs_rx = 0, g_test_plays = 0;

// ---------------- Helpers ----------------
static bool connected() { return C.sess && C.sess->connected(); }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->role() == net::Role::Client; }
static uint8_t my_id() { return C.sess ? C.sess->my_id() : 0; }

static bool is_ed_leader()
{
    if (!connected())
        return false;
    if (is_host())
        return true;
    return g_editor_full_fix && g_ed_leader_id != adventure::kNoLeader && g_ed_leader_id == my_id();
}

static bool is_ed_follower()
{
    if (!connected() || is_host())
        return false;
    return !is_ed_leader();
}

static uint8_t ed_leader_peer()
{
    if (is_host())
        return 0;
    if (g_editor_full_fix && g_ed_leader_id != adventure::kNoLeader)
        return g_ed_leader_id;
    return 0;
}

static wire::Key3 election_key_for(const wire::Key3& dk)
{
    if (adventure::PeerElection::is_empty_key(dk))
        return wire::Key3{0xED000001u, 0u, 0u};
    return dk;
}

static bool peer_reads_editor(uint8_t id)
{
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess->peer_families(id, has, f) && peer_supports(f, has);
}

static bool host_reads_editor()
{
    if (!C.sess)
        return false;
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess->host_families(has, f) && peer_supports(f, has);
}

static void* scenario_mode()
{
    if (!a_ScenarioModePtr || !skg::readable((void*)a_ScenarioModePtr, 4))
        return nullptr;
    return *(void**)a_ScenarioModePtr;
}

static void* scenario_data() { return modes::adventure_data(); }

static void* scenario_resource(void* data)
{
    if (!data || !skg::readable(data, 0x14))
        return nullptr;
    void* res = skg::field<void*>(data, 0x10);
    return (res && skg::readable(res, 0x2C2C)) ? res : nullptr;
}

static bool in_edit_mode()
{
    if (game::mode_id() != modes::kScenario || modes::adventure_sub_mode() != 1)
        return false;
    void* data = scenario_data();
    return scenario_resource(data) != nullptr;
}

static wire::Key3 current_draft_key()
{
    wire::Key3 k;
    modes::adventure_mission_key(k.v);
    return k;
}

static uint32_t next_nonzero(uint32_t& c)
{
    uint32_t t = net::now_ms();
    c = (c + 1u) ^ (t * 2654435761u);
    if (c == 0)
        c = 1u;
    return c;
}

static void throttled_feed(const std::string& msg)
{
    if (!C.feed || g_now - g_last_notice_at < kNoticeThrottleSec)
        return;
    g_last_notice_at = g_now;
    C.feed(msg);
}

static std::string player_label(uint8_t id)
{
    if (C.sess) {
        for (const auto& p : C.sess->players())
            if (p.id == id && !p.name.empty())
                return p.name;
    }
    char buf[24];
    snprintf(buf, sizeof buf, "Player %u", id);
    return buf;
}

static const char* reject_name(uint8_t r)
{
    using namespace wire::adv_editor;
    switch (r) {
    case REJECT_LEASE_HELD: return "locked by another player";
    case REJECT_NOT_FOUND: return "marker no longer exists";
    case REJECT_LIMIT: return "limit reached";
    case REJECT_INVALID: return "invalid edit";
    case REJECT_NOTHING_TO_UNDO: return "nothing to undo";
    case REJECT_NOTHING_TO_REDO: return "nothing to redo";
    default: return "rejected";
    }
}

// ---------------- Native Inspection & Mutation Helpers ----------------
static int native_num_acts(void* data)
{
    if (!data)
        return 1;
    if (a_GetNumActs)
        return std::clamp(skg::thiscall<int>(a_GetNumActs, data), 1, (int)wire::adv_editor::kMaxActs);
    void* res = scenario_resource(data);
    if (!res)
        return 1;
    uint8_t* b = skg::field<uint8_t*>(res, kResActsBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResActsEndOff);
    if (!b || !e || e < b)
        return 1;
    return std::clamp((int)((e - b) / kActStride), 1, (int)wire::adv_editor::kMaxActs);
}

static int native_current_act()
{
    if (!a_GetEditAct)
        return 0;
    return std::max(0, skg::cdecl_call<int>(a_GetEditAct));
}

static wire::Key3 native_captain_key(void* data)
{
    wire::Key3 k;
    void* res = scenario_resource(data);
    if (!res)
        return k;
    k.v[0] = skg::field<uint32_t>(res, kResCaptainOff + 0);
    k.v[1] = skg::field<uint32_t>(res, kResCaptainOff + 4);
    k.v[2] = skg::field<uint32_t>(res, kResCaptainOff + 8);
    return k;
}

static wire::Key3 native_class_key(void* data, int32_t class_id)
{
    wire::Key3 k;
    if (!data || class_id < 0 || !a_GetClass)
        return k;
    void* cls = skg::thiscall<void*>(a_GetClass, data, (int)class_id);
    if (!cls || !skg::readable(cls, 12))
        return k;
    k.v[0] = skg::field<uint32_t>(cls, 0);
    k.v[1] = skg::field<uint32_t>(cls, 4);
    k.v[2] = skg::field<uint32_t>(cls, 8);
    return k;
}

static int32_t native_first_class_id(void* data)
{
    void* res = scenario_resource(data);
    if (!res)
        return -1;
    uint8_t* b = skg::field<uint8_t*>(res, kResClassesBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResClassesEndOff);
    if (!b || !e || e < b + kClassEntryStride || !skg::readable(b, 4))
        return -1;
    return *(int32_t*)b;
}

static size_t ga_marker_cap()
{
    return std::max<size_t>(wire::adv_editor::kMaxMarkers,
                            static_cast<size_t>(modsdk_hooks::limit_effective(SC_LIMIT_GA_PROPS)));
}

static std::unordered_set<int32_t> native_class_ids(void* data)
{
    std::unordered_set<int32_t> ids;
    void* res = scenario_resource(data);
    if (!res)
        return ids;
    uint8_t* b = skg::field<uint8_t*>(res, kResClassesBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResClassesEndOff);
    if (!b || !e || e <= b)
        return ids;
    size_t count = std::min<size_t>((size_t)(e - b) / kClassEntryStride, ga_marker_cap());
    for (size_t i = 0; i < count; i++) {
        uint8_t* ent = b + i * kClassEntryStride;
        if (!skg::readable(ent, 4))
            break;
        int32_t cid = *(const int32_t*)ent;
        if (cid >= 0)
            ids.insert(cid);
    }
    return ids;
}

static int32_t resolve_or_create_class(void* data, int32_t preferred_id, const wire::Key3& key)
{
    if (!data)
        return -1;
    bool has_key = (key.v[0] != 0 || key.v[1] != 0 || key.v[2] != 0);
    if (preferred_id >= 0 && a_GetClass) {
        void* cls = skg::thiscall<void*>(a_GetClass, data, (int)preferred_id);
        if (cls && skg::readable(cls, 12)) {
            wire::Key3 existing = native_class_key(data, preferred_id);
            if (!has_key || existing == key)
                return preferred_id;
        }
    }
    if (has_key) {
        if (void* res = scenario_resource(data)) {
            uint8_t* b = skg::field<uint8_t*>(res, kResClassesBeginOff);
            uint8_t* e = skg::field<uint8_t*>(res, kResClassesEndOff);
            if (b && e && e > b) {
                size_t count = std::min<size_t>((size_t)(e - b) / kClassEntryStride, ga_marker_cap());
                for (size_t i = 0; i < count; i++) {
                    uint8_t* ent = b + i * kClassEntryStride;
                    if (!skg::readable(ent, kClassEntryBodyOff + 12))
                        break;
                    wire::Key3 ek;
                    ek.v[0] = *(uint32_t*)(ent + kClassEntryBodyOff + 0);
                    ek.v[1] = *(uint32_t*)(ent + kClassEntryBodyOff + 4);
                    ek.v[2] = *(uint32_t*)(ent + kClassEntryBodyOff + 8);
                    if (ek == key)
                        return *(int32_t*)ent;
                }
            }
        }
        if (a_CreateClass) {
            int created = skg::thiscall<int>(a_CreateClass, data, key.v);
            if (created >= 0)
                return created;
        }
    }
    if (preferred_id >= 0 && a_GetClass && skg::thiscall<void*>(a_GetClass, data, (int)preferred_id))
        return preferred_id;
    return native_first_class_id(data);
}

struct NativeMarkerInfo {
    void* marker = nullptr;
    uint32_t slot_idx = 0;
    int32_t class_id = -1;
    wire::Key3 class_key;
    uint8_t act = 0;
    float pos[3] = {};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float scale = 1.f;
    float elevation = 0.f;
};

// Reads the first act in which `class_id` is visible (cScenarioClass::mActs[a].mVisible != 0),
// falling back to clamped `fallback_act` if unavailable (BUG-1790 GAW-09).
static uint8_t native_class_first_visible_act(void* data, int32_t class_id, int fallback_act)
{
    int n_acts = native_num_acts(data);
    uint8_t fb = (uint8_t)std::clamp(fallback_act, 0, std::max(0, n_acts - 1));
    if (!data || class_id < 0 || !a_GetClass)
        return fb;
    void* cls = skg::thiscall<void*>(a_GetClass, data, (int)class_id);
    if (!cls || !skg::readable(cls, kClassActsEndOff + 4))
        return fb;
    uint8_t* beg = skg::field<uint8_t*>(cls, kClassActsBeginOff);
    uint8_t* end = skg::field<uint8_t*>(cls, kClassActsEndOff);
    if (!beg || !end || end <= beg)
        return fb;
    size_t count = std::min<size_t>((size_t)(end - beg) / kClassActStride, (size_t)wire::adv_editor::kMaxActs);
    for (size_t a = 0; a < count; a++) {
        uint8_t* row = beg + a * kClassActStride;
        if (!skg::readable(row, 1))
            break;
        if (*row != 0)
            return (uint8_t)a;
    }
    return fb;
}

static bool read_marker_info(void* data, void* marker, NativeMarkerInfo& out)
{
    if (!marker || !skg::readable(marker, kMarkerSlotIdxOff + 4))
        return false;
    int32_t cid = skg::field<int32_t>(marker, kMarkerClassOff);
    if (cid < 0)
        return false; // skip avatar (-2) or invalid
    out.marker = marker;
    out.class_id = cid;
    out.slot_idx = skg::field<uint32_t>(marker, kMarkerSlotIdxOff);
    out.class_key = native_class_key(data, cid);
    out.act = native_class_first_visible_act(data, cid, native_current_act());
    for (int i = 0; i < 3; i++)
        out.pos[i] = skg::field<float>(marker, kMarkerPosOff + i * 4);
    for (int i = 0; i < 4; i++)
        out.rot[i] = skg::field<float>(marker, kMarkerRotOff + i * 4);
    out.scale = skg::field<float>(marker, kMarkerScaleOff);
    out.elevation = skg::field<float>(marker, kMarkerElevationOff);
    if (!valid_elevation(out.elevation))
        out.elevation = 0.f;
    if (!wire::adv_editor::valid_rot(out.rot)) {
        out.rot[0] = out.rot[1] = out.rot[2] = 0.f;
        out.rot[3] = 1.f;
    }
    if (!wire::adv_editor::valid_scale(out.scale) || out.scale == 0.f)
        out.scale = 1.f;
    return wire::adv_editor::valid_pos(out.pos);
}

static std::vector<NativeMarkerInfo> scan_native_markers(void* data)
{
    std::vector<NativeMarkerInfo> out;
    void* res = scenario_resource(data);
    if (!res)
        return out;
    uint8_t* b = skg::field<uint8_t*>(res, kResMarkerPoolBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResMarkerPoolEndOff);
    if (!b || !e || e <= b)
        return out;
    size_t nslots = std::min<size_t>((size_t)(e - b) / kMarkerSlotStride, ga_marker_cap());
    for (size_t i = 0; i < nslots; i++) {
        uint8_t* slot = b + i * kMarkerSlotStride;
        if (!skg::readable(slot, kMarkerSlotStride))
            break;
        uint32_t hdr = *(uint32_t*)slot;
        if ((hdr & kMarkerSlotFreeBit) != 0)
            continue;
        NativeMarkerInfo info;
        if (read_marker_info(data, slot + kMarkerSlotBodyOff, info))
            out.push_back(info);
    }
    return out;
}

// Counts occupied slots in cScenarioResource's native marker pool (+0x2C10..+0x2C18, 1024-slot preallocated pool).
// Growing beyond capacity reallocates the pool and dangles existing actors' +0x18 mpScenarioMarker pointers (0x00ED8A1F AV, BUG-1880).
static size_t native_occupied_marker_slots(void* data, size_t* out_limit = nullptr)
{
    const size_t default_limit = ga_marker_cap();
    if (out_limit)
        *out_limit = default_limit;
    void* res = scenario_resource(data);
    if (!res)
        return 0;
    uint8_t* b = skg::field<uint8_t*>(res, kResMarkerPoolBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResMarkerPoolEndOff);
    uint8_t* cap = skg::field<uint8_t*>(res, kResMarkerPoolCapOff);
    if (!b || !e || e < b)
        return 0;
    size_t nslots = (size_t)(e - b) / kMarkerSlotStride;
    size_t cap_slots = (cap && cap >= e) ? (size_t)(cap - b) / kMarkerSlotStride : default_limit;
    size_t limit = std::min<size_t>(cap_slots > 0 ? cap_slots : default_limit, default_limit);
    if (out_limit)
        *out_limit = limit;
    if (nslots > limit)
        return nslots;
    size_t occupied = 0;
    for (size_t i = 0; i < nslots; i++) {
        uint8_t* slot = b + i * kMarkerSlotStride;
        if (!skg::readable(slot, 4))
            return limit;
        if ((*(const uint32_t*)slot & kMarkerSlotFreeBit) == 0)
            occupied++;
    }
    return occupied;
}

static bool marker_pool_at_limit(void* data, const char* where, bool quiet = false)
{
    size_t limit = ga_marker_cap();
    size_t occupied = native_occupied_marker_slots(data, &limit);
    if (occupied >= limit) {
        if (!quiet) {
            if (H)
                H->log(M, SK_WARN,
                       "adv_editor: refusing %s at native marker pool limit (%zu/%zu; BUG-1880 prevents pool reallocation AV)",
                       where, occupied, limit);
            throttled_feed(i18n::tr("Adventure Editor: marker limit reached (1024)"));
        }
        return true;
    }
    return false;
}

static void* find_native_marker_by_slot(void* data, uint32_t slot_idx)
{
    void* res = scenario_resource(data);
    if (!res || slot_idx >= ga_marker_cap())
        return nullptr;
    uint8_t* b = skg::field<uint8_t*>(res, kResMarkerPoolBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResMarkerPoolEndOff);
    if (!b || !e || e <= b)
        return nullptr;
    uint8_t* slot = b + (size_t)slot_idx * kMarkerSlotStride;
    if (slot < b || slot + kMarkerSlotStride > e || !skg::readable(slot, kMarkerSlotStride))
        return nullptr;
    if ((*(uint32_t*)slot & kMarkerSlotFreeBit) != 0)
        return nullptr;
    return slot + kMarkerSlotBodyOff;
}

static void bind_uid_slot(uint32_t uid, uint32_t slot_idx)
{
    if (auto it = g_uid_to_slot.find(uid); it != g_uid_to_slot.end())
        g_slot_to_uid.erase(it->second);
    if (auto it = g_slot_to_uid.find(slot_idx); it != g_slot_to_uid.end())
        g_uid_to_slot.erase(it->second);
    g_uid_to_slot[uid] = slot_idx;
    g_slot_to_uid[slot_idx] = uid;
}

static void unbind_uid(uint32_t uid)
{
    if (auto it = g_uid_to_slot.find(uid); it != g_uid_to_slot.end()) {
        g_slot_to_uid.erase(it->second);
        g_uid_to_slot.erase(it);
    }
}

static void write_marker_transform_native(void* data, void* marker, const float pos[3], const float rot[4], float scale,
                                          bool snap, float elevation = 0.f, bool write_elevation = false)
{
    if (!data || !marker || !skg::readable(marker, kMarkerElevationOff + 4) || !o_SyncMarkerTransform)
        return;
    if (!wire::adv_editor::valid_pos(pos) || !wire::adv_editor::valid_rot(rot) || !wire::adv_editor::valid_scale(scale))
        return;
    for (int i = 0; i < 3; i++)
        skg::field<float>(marker, kMarkerPosOff + i * 4) = pos[i];
    for (int i = 0; i < 4; i++)
        skg::field<float>(marker, kMarkerRotOff + i * 4) = rot[i];
    if (scale > 0.f)
        skg::field<float>(marker, kMarkerScaleOff) = scale;
    if (write_elevation && valid_elevation(elevation))
        skg::field<float>(marker, kMarkerElevationOff) = elevation;
    o_SyncMarkerTransform(data, marker, snap);
}

static bool is_native_history_open()
{
    void* hist = (void*)a_EditHistorySingleton;
    if (!hist || !skg::readable(hist, 0x24))
        return false;
    return skg::field<uint8_t>(hist, 0x20) == 0u;
}

static void post_lock_captain_ui_refresh_task(void*)
{
    if (!in_edit_mode())
        return;
    // SGA-34: Re-post 0x07A12A49 via IMessageManager (vt+0x14, matching EP1 0x00ED3AEB..0x00ED3B00)
    // so denied Follower's Lock Captain UI checkbox visually reflects the restored res+0x14C value.
    uintptr_t mm_get = a_IMessageMgrGet ? a_IMessageMgrGet : a_AppMessageMgrGet;
    if (!mm_get)
        return;
    void* mm = skg::cdecl_call<void*>(mm_get);
    if (mm && skg::readable(mm, 4))
        skg::vcall<void>(mm, 0x14 / 4, 0x07A12A49u, (void*)nullptr, (void*)nullptr);
}

static void restore_lock_captain_if_pending(void* data, bool from_tick = false)
{
    if (!g_restore_lock_captain_valid)
        return;
    g_restore_lock_captain_valid = false;
    if (void* res = scenario_resource(data))
        skg::field<uint8_t>(res, kResLockCaptainOff) = g_restore_lock_captain_val;
    if (from_tick) {
        if (H)
            H->run_outside_frame(post_lock_captain_ui_refresh_task, nullptr);
    } else {
        post_lock_captain_ui_refresh_task(nullptr);
    }
}

// Safely reads an eastl::string16 {beg, end, cap} at `data + off` into UTF-16 code units.
static void read_eastl_string16(void* data, uintptr_t off, std::vector<uint16_t>& out, size_t max_units)
{
    out.clear();
    if (!data || !skg::readable(data, off + 12))
        return;
    const uint16_t* beg = skg::field<const uint16_t*>(data, off + 0);
    const uint16_t* end = skg::field<const uint16_t*>(data, off + 4);
    if (!beg || !end || end <= beg)
        return;
    size_t n = std::min<size_t>((size_t)(end - beg), max_units);
    if (n == 0 || !skg::readable(beg, n * 2u))
        return;
    out.assign(beg, beg + n);
}

static bool read_adventure_meta_native(void* data, adv_editor_ext::AdventureMeta& out)
{
    out.name.clear();
    out.description.clear();
    out.tags.clear();
    if (!data || !skg::readable(data, kDataMetaTagsOff + 12))
        return false;
    const size_t max_text_units = std::max<size_t>(
        adv_editor_ext::AdventureMeta::kMaxDescUnits,
        static_cast<size_t>(modsdk_hooks::limit_effective(SC_LIMIT_GA_TEXT_BYTES)));
    read_eastl_string16(data, kDataMetaNameOff, out.name, adv_editor_ext::AdventureMeta::kMaxNameUnits);
    read_eastl_string16(data, kDataMetaDescOff, out.description, max_text_units);
    read_eastl_string16(data, kDataMetaTagsOff, out.tags, adv_editor_ext::AdventureMeta::kMaxTagsUnits);
    return true;
}

static void apply_adventure_meta_native(void* data, const adv_editor_ext::AdventureMeta& meta)
{
    if (!data || !skg::readable(data, kDataMetaTagsOff + 12))
        return;
    void* iface = (uint8_t*)data + 0x04;
    auto to_cstr = [](const std::vector<uint16_t>& v, std::vector<uint16_t>& buf) -> const uint16_t* {
        buf = v;
        buf.push_back(0u);
        return buf.data();
    };
    std::vector<uint16_t> nb, db, tb;
    if (o_SetName)
        o_SetName(iface, to_cstr(meta.name, nb));
    if (o_SetDesc)
        o_SetDesc(iface, to_cstr(meta.description, db));
    if (o_SetTags)
        o_SetTags(iface, to_cstr(meta.tags, tb));
}

struct OpReqWithExtra {
    wire::adv_editor::OpReq base;
    OpExtra extra;
    void write(net::Writer& w) const
    {
        base.write(w);
        write_op_extra_tail(w, extra);
    }
};

struct OpAppliedWithExtra {
    wire::adv_editor::OpApplied base;
    OpExtra extra;
    void write(net::Writer& w) const
    {
        base.write(w);
        write_op_extra_tail(w, extra);
    }
};

struct DragPreviewWithElev {
    wire::adv_editor::DragPreview base;
    float elevation = 0.f;
    void write(net::Writer& w) const
    {
        base.write(w);
        write_preview_elevation_tail(w, elevation);
    }
};

struct SnapshotChunkWithElevs {
    wire::adv_editor::SnapshotChunk base;
    std::vector<float> elevs;
    void write(net::Writer& w) const
    {
        base.write(w);
        write_snapshot_elevations_tail(w, elevs);
    }
};

static bool local_drag_active()
{
    return !g_drag_leases.empty() || !g_dirty_xforms.empty() || is_native_history_open();
}

static void note_remote_editor_commit()
{
    g_last_remote_blob_rev++;
    g_undo_router.note_remote_commit(g_last_remote_blob_rev);
}

static bool native_history_nonempty()
{
    void* hist = (void*)a_EditHistorySingleton;
    if (!hist || !skg::readable(hist, 0x24))
        return false;
    return (o_CanUndo && o_CanUndo(hist)) || (o_CanRedo && o_CanRedo(hist));
}

// Safely validates whether `ptr` is a live cScenarioMarker* inside cScenarioResource's marker pool (or a cGameData*
// whose +0x18 mpScenarioMarker points inside that pool) and maps it to its authoritative marker UID (BUG-1816 GD-64).
static uint32_t marker_ptr_to_uid(void* data, void* ptr)
{
    if (!data || !ptr)
        return 0;
    void* res = scenario_resource(data);
    if (!res)
        return 0;
    uint8_t* b = skg::field<uint8_t*>(res, kResMarkerPoolBeginOff);
    uint8_t* e = skg::field<uint8_t*>(res, kResMarkerPoolEndOff);
    if (!b || !e || e <= b)
        return 0;
    auto check_marker = [&](void* mp) -> uint32_t {
        if (!mp)
            return 0;
        uintptr_t p = (uintptr_t)mp;
        uintptr_t beg = (uintptr_t)b;
        uintptr_t end = (uintptr_t)e;
        if (p < beg + kMarkerSlotBodyOff || p >= end)
            return 0;
        uintptr_t off = p - beg - kMarkerSlotBodyOff;
        if ((off % kMarkerSlotStride) != 0)
            return 0;
        uint8_t* slot = b + off;
        if (slot + kMarkerSlotStride > e || !skg::readable(slot, kMarkerSlotStride))
            return 0;
        if ((*(uint32_t*)slot & kMarkerSlotFreeBit) != 0)
            return 0;
        if (skg::field<int32_t>(mp, kMarkerClassOff) < 0)
            return 0;
        uint32_t slot_idx = skg::field<uint32_t>(mp, kMarkerSlotIdxOff);
        auto it = g_slot_to_uid.find(slot_idx);
        return it == g_slot_to_uid.end() ? 0u : it->second;
    };
    if (uint32_t u = check_marker(ptr))
        return u;
    if (skg::readable(ptr, 0x1C)) {
        void* mp = skg::field<void*>(ptr, 0x18); // cGameData::mpScenarioMarker
        if (uint32_t u = check_marker(mp))
            return u;
    }
    return 0;
}

static uint32_t native_selected_marker_uid(void* data)
{
    if (!data || !a_EditStatePtr || !skg::readable((void*)a_EditStatePtr, 4))
        return 0;
    void* st = *(void**)a_EditStatePtr;
    if (!st || !skg::readable(st, 0x10))
        return 0;
    if (uint32_t u = marker_ptr_to_uid(data, skg::field<void*>(st, 0x08)))
        return u;
    return marker_ptr_to_uid(data, skg::field<void*>(st, 0x0C));
}

// Re-applies Leader's authoritative marker transforms to native markers before serializing BLOB_RESOURCE (BUG-1816 GD-49).
static void reapply_authoritative_markers_native(void* data)
{
    if (!data || !is_ed_leader() || !g_host.active())
        return;
    callguard::Hold applying(g_applying);
    for (const auto& [uid, rec] : g_host.state.markers) {
        auto sit = g_uid_to_slot.find(uid);
        if (sit == g_uid_to_slot.end())
            continue;
        if (void* m = find_native_marker_by_slot(data, sit->second))
            write_marker_transform_native(data, m, rec.pos, rec.rot, rec.scale, true,
                                          g_host.state.elevation_of(uid), true);
    }
}

// ---------------- Wire Senders & Full Blob Sync (BUG-1653 / BUG-1671) ----------------
static void send_direct_u8(uint8_t peer, uint8_t kind, const auto& payload, bool reliable = true)
{
    if (!C.sess)
        return;
    net::Writer w;
    w.u8(kind);
    payload.write(w);
    if (reliable)
        C.sess->send_reliable_to(peer, net::MSG_ADV_EDITOR, w);
    else
        C.sess->send_unreliable_to(peer, net::MSG_ADV_EDITOR, w);
}

static void send_to_peer_u8(uint8_t peer, uint8_t kind, const auto& payload, bool reliable = true)
{
    if (!C.sess)
        return;
    if (is_host()) {
        if (peer != 0 && peer != 0xFF)
            send_direct_u8(peer, kind, payload, reliable);
        return;
    }
    if (peer == 0) {
        send_direct_u8(0, kind, payload, reliable);
        return;
    }
    if (!g_editor_full_fix || !host_reads_editor())
        return;
    net::Writer inner;
    payload.write(inner);
    if (inner.data.size() > adventure::ext::kMaxRelayPayload)
        return;
    adventure::ext::RelayEnvelope env;
    env.target_peer = peer;
    env.orig_sender = my_id();
    env.inner_kind = kind;
    env.reliable = reliable ? 1u : 0u;
    env.payload = std::move(inner.data);
    send_direct_u8(0, adv_editor_ext::K_ED_RELAY, env, reliable);
}

static void send_to_peer(uint8_t peer, wire::adv_editor::Kind kind, const auto& payload, bool reliable = true)
{
    send_to_peer_u8(peer, (uint8_t)kind, payload, reliable);
}

static void broadcast_editor_u8(uint8_t kind, const auto& payload, bool reliable = true, uint8_t except = 0xFF)
{
    if (!is_ed_leader() || !C.sess)
        return;
    if (is_host()) {
        for (const auto& p : C.sess->players()) {
            if (p.id == 0 || p.id == except || !peer_reads_editor(p.id))
                continue;
            send_direct_u8(p.id, kind, payload, reliable);
        }
        return;
    }
    if (g_editor_full_fix && host_reads_editor()) {
        if (except == 0xFF) {
            send_to_peer_u8(0xFF, kind, payload, reliable);
        } else {
            std::vector<uint8_t> ids;
            const auto& pls = C.sess->players();
            ids.reserve(pls.size());
            for (const auto& p : pls)
                ids.push_back(p.id);
            for (uint8_t pid : adventure::guest_leader_relay_targets(ids, my_id(), except))
                send_to_peer_u8(pid, kind, payload, reliable);
        }
    }
}

static void broadcast_editor(wire::adv_editor::Kind kind, const auto& payload, bool reliable = true,
                             uint8_t except = 0xFF)
{
    broadcast_editor_u8((uint8_t)kind, payload, reliable, except);
}

static void host_broadcast_ed_leader_for(const wire::Key3& ekey)
{
    if (!is_host() || !C.sess || adventure::PeerElection::is_empty_key(ekey))
        return;
    auto members = g_ed_election.members_of(ekey);
    uint8_t ldr = g_ed_election.leader_of(ekey);
    adv_editor_ext::EdLeader info{ekey, ldr, (uint8_t)std::min<size_t>(members.size(), 16u)};
    for (uint8_t pid : members) {
        if (pid == 0)
            g_ed_leader_id = ldr;
        else if (peer_reads_editor(pid))
            send_direct_u8(pid, adv_editor_ext::K_ED_LEADER, info, true);
    }
}

static bool serialize_scenario_resource(void* data, std::vector<uint8_t>& out)
{
    out.clear();
    if (!data || !a_ResourceWrite || !a_MemoryStreamCtor || !a_MemoryStreamSetOption || !a_MemoryStreamGetData)
        return false;
    void* res = scenario_resource(data);
    if (!res)
        return false;
    alignas(16) uint8_t ms[0x24] = {};
    skg::thiscall<void*>(a_MemoryStreamCtor, ms, (void*)nullptr, 0u, "CoopScenarioRes");
    skg::thiscall<void>(a_MemoryStreamSetOption, ms, 1, 1.0f);
    bool ok = skg::thiscall<bool>(a_ResourceWrite, res, (void*)ms);
    if (ok) {
        uint32_t sz = skg::vcall<uint32_t>(ms, 0x1C / 4);
        void* ptr = skg::thiscall<void*>(a_MemoryStreamGetData, ms);
        if (ptr && sz > 0 && sz <= adv_editor_ext::kMaxBlobBytes && skg::readable(ptr, sz)) {
            out.resize(sz);
            std::memcpy(out.data(), ptr, sz);
        } else {
            ok = false;
        }
    }
    skg::vcall<void>(ms, 0x00 / 4, 0u);
    return ok && !out.empty();
}

static bool serialize_terraform_props(void* tf, std::vector<uint8_t>& out)
{
    out.clear();
    if (!tf || !skg::readable(tf, 0x14) || !a_TerraformWriteProps || !a_PropertyListWrite ||
        !a_MemoryStreamCtor || !a_MemoryStreamSetOption || !a_MemoryStreamGetData)
        return false;
    skg::thiscall<void>(a_TerraformWriteProps, tf);
    void* pl = skg::field<void*>(tf, 0x0C);
    if (!pl || !skg::readable(pl, 0x38))
        return false;
    alignas(16) uint8_t ms[0x24] = {};
    skg::thiscall<void*>(a_MemoryStreamCtor, ms, (void*)nullptr, 0u, "CoopTerraformProps");
    skg::thiscall<void>(a_MemoryStreamSetOption, ms, 1, 1.0f);
    bool ok = skg::thiscall<bool>(a_PropertyListWrite, pl, (void*)ms);
    if (ok) {
        uint32_t sz = skg::vcall<uint32_t>(ms, 0x1C / 4);
        void* ptr = skg::thiscall<void*>(a_MemoryStreamGetData, ms);
        if (ptr && sz > 0 && sz <= adv_editor_ext::kMaxBlobBytes && skg::readable(ptr, sz)) {
            out.resize(sz);
            std::memcpy(out.data(), ptr, sz);
        } else {
            ok = false;
        }
    }
    skg::vcall<void>(ms, 0x00 / 4, 0u);
    return ok && !out.empty();
}

static void drain_outgoing_blobs(bool flush_all = false)
{
    if (!g_editor_full_fix || !connected() || !C.sess || g_blob_out_queues.empty())
        return;
    std::vector<uint8_t> peers;
    peers.reserve(g_blob_out_queues.queues.size());
    for (const auto& [peer, _] : g_blob_out_queues.queues)
        peers.push_back(peer);
    // Drain oldest queued blob_id first so no queue priority inversion can deliver a newer blob ahead of an older one.
    std::sort(peers.begin(), peers.end(), [](uint8_t a, uint8_t b) {
        const auto& qa = g_blob_out_queues.queues.at(a);
        const auto& qb = g_blob_out_queues.queues.at(b);
        uint32_t ba = qa.empty() ? 0xFFFFFFFFu : qa.front().blob_id;
        uint32_t bb = qb.empty() ? 0xFFFFFFFFu : qb.front().blob_id;
        if (ba != bb)
            return ba < bb;
        return a < b;
    });
    for (uint8_t peer : peers) {
        uint8_t wire_peer = is_host() ? peer : 0u;
        size_t max_chunks = flush_all ? (size_t)adv_editor_ext::kMaxBlobChunks * 2u : kBlobMaxChunksPerTick;
        g_blob_out_queues.drain_peer(
            peer, max_chunks,
            [&]() {
                return flush_all ? (C.sess != nullptr)
                                 : (C.sess && C.sess->pending_to(wire_peer) < kBlobPendingWindow);
            },
            [&](const adv_editor_ext::BlobChunk& c) {
                send_to_peer_u8(peer, adv_editor_ext::K_ED_BLOB_CHUNK, c, true);
            });
    }
}

static void send_editor_blob(uint8_t blob_kind, const std::vector<uint8_t>& bytes, uint8_t target_peer = 0xFF,
                             uint8_t except = 0xFF, uint8_t origin_actor = 0xFF)
{
    if (!g_editor_full_fix || !C.sess || bytes.empty() || bytes.size() > adv_editor_ext::kMaxBlobBytes)
        return;
    wire::adv_editor::DraftHeader hdr;
    uint32_t base_rev = 0;
    if (is_ed_leader() && g_host.active()) {
        hdr = {g_host.state.draft_key, g_host.state.session_id};
        base_rev = g_host.state.rev;
    } else if (is_ed_follower() && g_guest.synced) {
        hdr = {g_guest.state.draft_key, g_guest.state.session_id};
        base_rev = g_guest.state.rev;
    } else {
        return;
    }

    uint32_t bid = ++g_blob_seq;
    if (bid == 0)
        bid = ++g_blob_seq;
    uint8_t actor = (origin_actor != 0xFF) ? origin_actor : my_id();
    auto chunks = adv_editor_ext::split_blob(hdr.draft_key, hdr.session_id, bid, blob_kind, actor, bytes, true, base_rev);
    if (chunks.empty())
        return;
    if (is_ed_follower() && actor == my_id())
        g_last_local_blob_crc[blob_kind] = chunks[0].crc32;
    if (target_peer != 0xFF) {
        g_blob_out_queues.enqueue(target_peer, chunks);
    } else if (is_ed_leader()) {
        if (is_host()) {
            for (const auto& p : C.sess->players()) {
                if (p.id == 0 || p.id == except || !peer_reads_editor(p.id))
                    continue;
                g_blob_out_queues.enqueue(p.id, chunks);
            }
        } else if (host_reads_editor()) {
            // Always enqueue per-peer on Guest-Leader (never mix queues[0xFF] with queues[pid]) so newer blobs
            // cleanly supersede older unsent blobs of the same kind for each peer with zero priority inversion.
            std::vector<uint8_t> ids;
            const auto& pls = C.sess->players();
            ids.reserve(pls.size());
            for (const auto& p : pls)
                ids.push_back(p.id);
            for (uint8_t pid : adventure::guest_leader_relay_targets(ids, my_id(), except))
                g_blob_out_queues.enqueue(pid, chunks);
        }
    } else {
        g_blob_out_queues.enqueue(ed_leader_peer(), chunks);
    }
    drain_outgoing_blobs();
    g_blobs_tx++;
}

static void send_current_meta(void* data, uint8_t target_peer = 0xFF, uint8_t except = 0xFF,
                              uint8_t origin_actor = 0xFF)
{
    if (!g_editor_full_fix || !C.sess || !data)
        return;
    wire::adv_editor::DraftHeader hdr;
    if (is_ed_leader() && g_host.active())
        hdr = {g_host.state.draft_key, g_host.state.session_id};
    else if (is_ed_follower() && g_guest.synced)
        hdr = {g_guest.state.draft_key, g_guest.state.session_id};
    else
        return;
    adv_editor_ext::AdventureMeta meta;
    if (!read_adventure_meta_native(data, meta))
        return;
    meta.draft_key = hdr.draft_key;
    meta.session_id = hdr.session_id;
    meta.actor_id = (origin_actor != 0xFF) ? origin_actor : my_id();
    if (target_peer != 0xFF)
        send_to_peer_u8(target_peer, adv_editor_ext::K_ED_META, meta, true);
    else if (is_ed_leader())
        broadcast_editor_u8(adv_editor_ext::K_ED_META, meta, true, except);
    else
        send_to_peer_u8(ed_leader_peer(), adv_editor_ext::K_ED_META, meta, true);
}

static void broadcast_snapshot_chunks(uint8_t target_peer = 0xFF)
{
    auto chunks = g_host.build_snapshot_chunks();
    for (const auto& c : chunks) {
        SnapshotChunkWithElevs msg{c, g_host.elevations_for_chunk(c)};
        if (target_peer != 0xFF)
            send_to_peer(target_peer, wire::adv_editor::K_SNAPSHOT, msg, true);
        else
            broadcast_editor(wire::adv_editor::K_SNAPSHOT, msg, true);
    }
    if (!chunks.empty())
        g_snaps_tx++;
}

static void broadcast_resource_blob_from_native_edit(const std::vector<uint8_t>& blob,
                                                       std::pair<size_t, uint32_t> restored = {})
{
    if (is_ed_leader() && g_host.active() && connected()) {
        g_host.bump_rev_snapshot_only(true, restored);
        // SGA-19: Broadcast K_SNAPSHOT ahead of paced BLOB_RESOURCE so Followers establish authoritative
        // UIDs and rev before BLOB_RESOURCE finishes assembling (base_rev <= g_guest.state.rev).
        broadcast_snapshot_chunks();
        send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob);
        if (void* data = scenario_data())
            send_current_meta(data);
    } else {
        send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob);
    }
}

static void rebind_markers_after_reload(void* data)
{
    auto native = scan_native_markers(data);
    const bool leader = is_ed_leader();
    DraftState* stp = leader ? (g_host.active() ? &g_host.state : nullptr)
                             : (g_guest.synced ? &g_guest.state : nullptr);
    std::unordered_map<uint32_t, uint32_t> prev_slot_to_uid = std::move(g_slot_to_uid);
    g_uid_to_slot.clear();
    g_slot_to_uid.clear();
    if (!stp)
        return;

    std::vector<wire::adv_editor::MarkerRec> recs;
    std::vector<float> elevs;
    std::vector<uint32_t> pref_uids;
    recs.reserve(native.size());
    elevs.reserve(native.size());
    pref_uids.reserve(native.size());
    for (const auto& info : native) {
        wire::adv_editor::MarkerRec r;
        r.class_id = info.class_id;
        r.class_key = info.class_key;
        r.act = info.act;
        for (int i = 0; i < 3; i++)
            r.pos[i] = info.pos[i];
        for (int i = 0; i < 4; i++)
            r.rot[i] = info.rot[i];
        r.scale = info.scale;
        recs.push_back(r);
        elevs.push_back(info.elevation);
        auto pit = prev_slot_to_uid.find(info.slot_idx);
        pref_uids.push_back(pit != prev_slot_to_uid.end() ? pit->second : 0u);
    }

    uint32_t next_id = leader ? g_host.next_uid : (stp->markers.empty() ? 1u : stp->markers.rbegin()->first + 1u);
    LeaseTable* leases = leader ? &g_host.leases : &g_guest.leases;
    uint8_t n_acts = (uint8_t)native_num_acts(data);
    uint8_t fb_act = (uint8_t)std::clamp(native_current_act(), 0, std::max(0, (int)n_acts - 1));
    auto assigned = rebind_draft_markers(*stp, leases, next_id, recs, elevs, n_acts, fb_act,
                                         native_captain_key(data), &pref_uids);
    for (size_t i = 0; i < native.size() && i < assigned.size(); i++)
        bind_uid_slot(assigned[i], native[i].slot_idx);
    if (leader)
        g_host.next_uid = next_id;

    for (auto it = g_dirty_xforms.begin(); it != g_dirty_xforms.end();) {
        if (stp->markers.find(it->first) == stp->markers.end())
            it = g_dirty_xforms.erase(it);
        else
            ++it;
    }
    for (auto it = g_drag_leases.active.begin(); it != g_drag_leases.active.end();) {
        if (stp->markers.find(it->first) == stp->markers.end())
            it = g_drag_leases.active.erase(it);
        else
            ++it;
    }
}

static bool serialize_authoritative_resource_for_broadcast(void* data, std::vector<uint8_t>& out)
{
    if (is_ed_leader() && g_host.active())
        reapply_authoritative_markers_native(data);
    return serialize_scenario_resource(data, out);
}

static void remember_act_resource(void* data)
{
    std::vector<uint8_t> blob;
    if (g_editor_full_fix && serialize_authoritative_resource_for_broadcast(data, blob))
        g_host.remember_act_resource(blob.size(), adv_editor_ext::crc32_bytes(blob.data(), blob.size()));
}

static void send_snapshot_to_peer(uint8_t peer, bool force_terraform = false);
static void reconcile_snapshot_native_now(void* data);
static void host_ensure_session(void* data, uint8_t skip_reset_peer = 0xFF);

static void apply_scenario_resource_blob(void* data, const std::vector<uint8_t>& bytes, uint8_t actor_id = kNoOwner,
                                         bool rebroadcast_merged = false, bool preserve_markers = true,
                                         bool has_base_rev = false, uint32_t base_rev = 0)
{
    if (!data || bytes.empty() || !a_ResourceRead || !a_FixedMemoryStreamCtor || !a_ClearScene ||
        !a_PrepareReload || !a_RebuildScene)
        return;
    // Reject truncated/invalid blobs before calling ClearScene so we never wipe a live editor scene (BUG-1696).
    if (!adv_editor_ext::valid_scenario_resource_header(bytes.data(), bytes.size()))
        return;
    // Reject stale follower BLOB_RESOURCE snapshots on Leader before ClearScene so concurrent Leader edits
    // are never overwritten; resend the current authoritative snapshot to bring the follower up to date.
    if (is_ed_leader() && g_host.is_stale_resource_blob(actor_id, my_id(), has_base_rev, base_rev)) {
        H->log(M, SK_WARN,
               "adv_editor: rejecting stale BLOB_RESOURCE from peer %u (base_rev=%u != host_rev=%u)",
               (unsigned)actor_id, base_rev, g_host.state.rev);
        send_snapshot_to_peer(actor_id, false);
        return;
    }
    void* res = scenario_resource(data);
    void* sm = scenario_mode();
    if (!res || !sm || !skg::readable(sm, 0xD0))
        return;

    // Backup current resource before ClearScene so a mid-stream ResourceRead failure can recover cleanly (BUG-1696).
    std::vector<uint8_t> backup;
    serialize_scenario_resource(data, backup);
    // SGA-18: Snapshot live cast classes prior to ClearScene/ResourceRead so Leader can detect classes
    // restored by a Follower's native Undo RemoveClass and adopt their markers before Pass C runs.
    std::unordered_set<int32_t> pre_classes;
    if (is_ed_leader() && g_host.active() && preserve_markers)
        pre_classes = native_class_ids(data);

    // Exact verified scene-reload sequence from EditHistory restore (0x00F46400)
    if (a_SelectionPtr && skg::readable((void*)a_SelectionPtr, 4)) {
        void* sel = *(void**)a_SelectionPtr;
        if (sel && skg::readable(sel, 4))
            skg::vcall<void>(sel, 0x20 / 4, 0u);
    }
    skg::thiscall<void>(a_ClearScene, data);

    alignas(16) uint8_t fms[0x18] = {};
    skg::thiscall<void*>(a_FixedMemoryStreamCtor, fms, (void*)bytes.data(), (uint32_t)bytes.size());
    bool ok = skg::thiscall<bool>(a_ResourceRead, res, (void*)fms);
    skg::vcall<void>(fms, 0x00 / 4, 0u);
    if (!ok) {
        if (backup.empty())
            return;
        alignas(16) uint8_t bfms[0x18] = {};
        skg::thiscall<void*>(a_FixedMemoryStreamCtor, bfms, (void*)backup.data(), (uint32_t)backup.size());
        bool restored = skg::thiscall<bool>(a_ResourceRead, res, (void*)bfms);
        skg::vcall<void>(bfms, 0x00 / 4, 0u);
        if (!restored)
            return;
    }

    bool need_post = skg::thiscall<bool>(a_PrepareReload, data);
    int raw_act = native_current_act();
    int act = adv_editor_ext::clamp_editor_act(raw_act, native_num_acts(data), (int)wire::adv_editor::kMaxActs);
    if (a_SetEditAct && act != raw_act)
        skg::cdecl_call<void>(a_SetEditAct, act);
    int sub = skg::field<int>(sm, 0xCC);
    skg::thiscall<void>(a_RebuildScene, data, sub, act, true, true);
    if (a_UpdateModels) {
        if (void* nm = game::noun_manager())
            skg::thiscall<void>(a_UpdateModels, nm);
    }
    skg::thiscall<void>(a_RebuildScene, data, sub, act, false, false);
    if (need_post && a_PostReload)
        skg::thiscall<void>(a_PostReload, data);
    if (a_RefreshUI)
        skg::cdecl_call<void>(a_RefreshUI);
    if (a_AppMessageMgrGet) {
        void* mm = skg::cdecl_call<void*>(a_AppMessageMgrGet);
        if (mm && skg::readable(mm, 4))
            skg::vcall<void>(mm, 0x14 / 4, 0x072BDB11u, (void*)nullptr, (void*)nullptr);
    }
    // Preserve Leader's authoritative markers/acts/captain via reconcile_snapshot_native_now instead of
    // overwriting g_host.state.markers with fresh scan results. First prune any markers whose cast class
    // was deleted in the incoming BLOB_RESOURCE so Pass D never resurrects deleted classes/markers.
    if (is_ed_leader() && g_host.active() && preserve_markers) {
        if (a_GetClass) {
            auto pruned = g_host.prune_missing_classes([data](int32_t cid) {
                return cid >= 0 && skg::thiscall<void*>(a_GetClass, data, (int)cid) != nullptr;
            });
            for (uint32_t uid : pruned) {
                unbind_uid(uid);
                g_dirty_xforms.erase(uid);
                g_drag_leases.forget(uid);
            }
        }
        // SGA-18: Adopt markers belonging to cast classes newly restored by the incoming BLOB_RESOURCE
        // (e.g. Follower native Undo RemoveClass) before reconcile_snapshot_native_now Pass C runs.
        if (ok) {
            auto loaded_markers = scan_native_markers(data);
            for (const auto& info : loaded_markers) {
                if (info.class_id < 0 || pre_classes.count(info.class_id) != 0)
                    continue;
                if (g_host.state.markers.size() >= ga_marker_cap())
                    break;
                wire::adv_editor::MarkerRec rec;
                rec.uid = allocate_marker_uid(g_host.next_uid, g_host.state);
                rec.class_id = info.class_id;
                rec.class_key = info.class_key;
                rec.act = info.act;
                for (int i = 0; i < 3; i++)
                    rec.pos[i] = info.pos[i];
                for (int i = 0; i < 4; i++)
                    rec.rot[i] = info.rot[i];
                rec.scale = info.scale;
                g_host.state.markers[rec.uid] = rec;
                if (valid_elevation(info.elevation))
                    g_host.state.marker_elevations[rec.uid] = info.elevation;
                bind_uid_slot(rec.uid, info.slot_idx);
            }
        }
        reconcile_snapshot_native_now(data);
        if (a_RefreshUI)
            skg::cdecl_call<void>(a_RefreshUI);
    } else if (is_ed_follower() && g_guest.synced && preserve_markers &&
               (!has_base_rev || base_rev <= g_guest.state.rev)) {
        // SGA-19: Follower already holds authoritative K_SNAPSHOT (and possibly newer K_OP_APPLIED deltas
        // that arrived while this paced BLOB_RESOURCE drained). Reconcile the freshly reloaded scene
        // against g_guest.state instead of overwriting g_guest.state via rebind_markers_after_reload.
        g_uid_to_slot.clear();
        g_slot_to_uid.clear();
        reconcile_snapshot_native_now(data);
        if (a_RefreshUI)
            skg::cdecl_call<void>(a_RefreshUI);
    } else {
        rebind_markers_after_reload(data);
    }
    if (ok) {
        g_blobs_rx++;
        if (actor_id != kNoOwner && actor_id != my_id()) {
            // Raise GD-50 barrier at actual apply time so any local native edit made while this blob was
            // queued/deferred cannot roll back this peer's BLOB_RESOURCE.
            note_remote_editor_commit();
            throttled_feed(player_label(actor_id) +
                           i18n::tr(" edited Acts / Adventure settings"));
        }
        // Broadcast authoritative K_SNAPSHOT + merged BLOB_RESOURCE to ALL followers (no except_peer exclusion)
        // so concurrent senders cannot stay stuck on an older interleaved blob and always converge.
        if (is_ed_leader() && g_host.active() && connected()) {
            g_host.bump_rev_snapshot_only(actor_id != my_id());
            broadcast_snapshot_chunks();
            if (rebroadcast_merged) {
                std::vector<uint8_t> merged;
                if (serialize_scenario_resource(data, merged)) {
                    uint8_t origin = (actor_id != kNoOwner) ? actor_id : my_id();
                    send_editor_blob(adv_editor_ext::BLOB_RESOURCE, merged, 0xFF, 0xFF, origin);
                }
            }
        }
    }
}

static bool scenario_loader_ready()
{
    if (!a_ScenarioLoaderState || !skg::readable((void*)a_ScenarioLoaderState, 4))
        return true;
    return *(const uint32_t*)a_ScenarioLoaderState == 4u;
}

static void apply_terraform_props_blob(const std::vector<uint8_t>& bytes, uint8_t actor_id = kNoOwner)
{
    if (bytes.empty() || !a_PropertyListCtor || !a_PropertyListRead || !a_FixedMemoryStreamCtor ||
        !a_TerraformLoadProps || !a_TerraformApplyChanges)
        return;
    void* sm = scenario_mode();
    if (!sm || !skg::readable(sm, 0x20))
        return;
    void* tf = skg::field<void*>(sm, 0x18);
    if (!tf || !skg::readable(tf, 0x1C0))
        return;

    alignas(16) uint8_t pl[0x38] = {};
    alignas(16) uint8_t fms[0x18] = {};
    skg::thiscall<void*>(a_PropertyListCtor, pl);
    skg::thiscall<void*>(a_FixedMemoryStreamCtor, fms, (void*)bytes.data(), (uint32_t)bytes.size());
    bool ok = skg::thiscall<bool>(a_PropertyListRead, pl, (void*)fms);
    skg::vcall<void>(fms, 0x00 / 4, 0u);
    if (ok) {
        uint32_t prev_music[3] = {
            skg::field<uint32_t>(tf, 0xF4),
            skg::field<uint32_t>(tf, 0xF8),
            skg::field<uint32_t>(tf, 0xFC),
        };
        // PropertyList::Read leaves pl->mpParent (+0x30) null even when property 0x00B2CCCB (Planet Theme parent)
        // is present in mPropertyMap. SGA-35: Check PropertyList::HasProperty(0x00B2CCCB) BEFORE ApplyParentProperty
        // so we restore orig_parent ONLY when 0x00B2CCCB existed in pl yet failed to resolve (never when switching
        // to a legitimately parentless base theme / Default Theme).
        const bool blob_had_parent_prop =
            a_PropertyListHasProperty
                ? skg::thiscall<bool>(a_PropertyListHasProperty, (void*)pl, 0x00B2CCCBu)
                : (skg::readable(pl, 4) && skg::vcall<bool>(pl, 0x1C / 4, 0x00B2CCCBu));
        if (a_PropManagerGet && a_PropManagerApplyParent) {
            if (void* pm = skg::cdecl_call<void*>(a_PropManagerGet))
                skg::thiscall<void>(a_PropManagerApplyParent, pm, (void*)pl);
        }
        void* tf_pl = skg::field<void*>(tf, 0x0C);
        void* orig_parent = (tf_pl && skg::readable(tf_pl, 0x38)) ? skg::field<void*>(tf_pl, 0x30) : nullptr;
        if (orig_parent && !skg::readable(orig_parent, 4))
            orig_parent = nullptr;
        if (orig_parent)
            skg::vcall<uint32_t>(orig_parent, 0x00 / 4); // AddRef so LoadProps->SetParent cannot free it
        skg::thiscall<void>(a_TerraformLoadProps, tf, (void*)pl);
        void* new_parent = (tf_pl && skg::readable(tf_pl, 0x38)) ? skg::field<void*>(tf_pl, 0x30) : nullptr;
        if (orig_parent) {
            if (should_restore_orig_terraform_parent(true, blob_had_parent_prop, new_parent != nullptr) &&
                a_PropertyListSetParent && tf_pl && skg::readable(tf_pl, 0x38))
                skg::thiscall<void>(a_PropertyListSetParent, tf_pl, orig_parent);
            skg::vcall<uint32_t>(orig_parent, 0x04 / 4); // Release our guard ref
        }
        skg::thiscall<void>(a_TerraformApplyChanges, tf);
        // If incoming terraform properties changed the planet music key (0x48C74C5C -> tf+0xF4..0xFC),
        // restart music playback via o_TerraformSetMusic (0x00F339F0).
        if (o_TerraformSetMusic) {
            uint32_t new_music[3] = {
                skg::field<uint32_t>(tf, 0xF4),
                skg::field<uint32_t>(tf, 0xF8),
                skg::field<uint32_t>(tf, 0xFC),
            };
            if (new_music[0] != prev_music[0] || new_music[1] != prev_music[1] || new_music[2] != prev_music[2]) {
                skg::field<uint32_t>(tf, 0xF4) = prev_music[0];
                skg::field<uint32_t>(tf, 0xF8) = prev_music[1];
                skg::field<uint32_t>(tf, 0xFC) = prev_music[2];
                o_TerraformSetMusic(tf, new_music);
            }
        }
        g_terraform_dirty = true;
        g_last_terraform_data = scenario_data();
        g_blobs_rx++;
        if (actor_id != kNoOwner && actor_id != my_id()) {
            // Raise GD-50 barrier at actual apply time so any local native edit made while this blob was
            // queued/deferred cannot roll back this peer's BLOB_TERRAFORM.
            note_remote_editor_commit();
            throttled_feed(player_label(actor_id) +
                           i18n::tr(" edited Terrain / Planet settings"));
        }
    }
    skg::vcall<void>(pl, 0x08 / 4, 0u);
}

static void send_snapshot_to_peer(uint8_t peer, bool force_terraform)
{
    broadcast_snapshot_chunks(peer);
    // BUG-1671 / BUG-1739 / BUG-1790 (GAW-11): Also send full cScenarioResource, metadata (Title/Desc/Tags),
    // and Terraform PropertyList blobs so late joiners and Test Play returners converge completely.
    if (g_editor_full_fix) {
        if (void* data = scenario_data()) {
            std::vector<uint8_t> blob;
            if (serialize_authoritative_resource_for_broadcast(data, blob))
                send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob, peer);
            send_current_meta(data, peer);
        }
        if (scenario_loader_ready()) {
            if (void* sm = scenario_mode(); sm && skg::readable(sm, 0x20)) {
                if (void* tf = skg::field<void*>(sm, 0x18)) {
                    bool tf_native_dirty = skg::readable(tf, 0x1C0) && skg::field<uint8_t>(tf, 0x1BA) != 0;
                    if (g_terraform_dirty || force_terraform || tf_native_dirty) {
                        std::vector<uint8_t> tf_blob;
                        if (serialize_terraform_props(tf, tf_blob))
                            send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_blob, peer);
                    }
                }
            }
        }
    }
    for (const auto& [uid, le] : g_host.leases.leases) {
        if (le.expires_at <= g_now)
            continue;
        wire::adv_editor::LeaseMsg lm;
        lm.hdr = {g_host.state.draft_key, g_host.state.session_id};
        lm.action = wire::adv_editor::LEASE_GRANT;
        lm.uid = uid;
        lm.owner_id = le.owner;
        lm.ttl_ms = (uint32_t)std::clamp((le.expires_at - g_now) * 1000.0, 250.0,
                                         (double)wire::adv_editor::kMaxLeaseTtlMs);
        send_to_peer(peer, wire::adv_editor::K_LEASE, lm, true);
    }
}

static uint32_t guest_send_op_req(const wire::adv_editor::OpData& op, const OpExtra* extra = nullptr);

// ---------------- Outside-Frame Native Apply Queue ----------------
static void apply_op_native_now(void* data, const wire::adv_editor::OpApplied& a, const OpExtra& extra = OpExtra{})
{
    using namespace wire::adv_editor;
    const OpData& op = a.op;
    switch (op.kind) {
    case OP_CREATE_MARKER: {
        // Check if this is our own follower UI create returning from leader
        if (is_ed_follower() && a.actor_id == my_id() && a.client_op_id != 0) {
            PendingLocalCreate plc;
            if (g_pending_local_creates.take(a.client_op_id, plc)) {
                if (plc.cancelled) {
                    // SGA-24: Local invalid Paste / quick invalid drop already deleted the local slot before
                    // K_OP_APPLIED arrived: emit a non-history cancel-create OP_DELETE_MARKER so Leader deletes
                    // uid and erases the matching OP_CREATE_MARKER from history[actor].undo without pushing a
                    // second phantom undo entry.
                    OpData del;
                    del.kind = OP_DELETE_MARKER;
                    del.uid = op.uid;
                    OpExtra del_ex;
                    del_ex.cancel_create = true;
                    guest_send_op_req(del, &del_ex);
                    return;
                }
                if (void* m = find_native_marker_by_slot(data, plc.slot_idx)) {
                    bind_uid_slot(op.uid, plc.slot_idx);
                    if (plc.transform_updated) {
                        // Follower moved cursor during Paste (Ctrl+C/Ctrl+V) while create was in flight:
                        // keep latest cursor transform and forward OP_TRANSFORM_MARKER instead of snapping to P_old.
                        write_marker_transform_native(data, m, plc.pos, plc.rot, plc.scale, true, plc.elevation, true);
                        OpData xop;
                        xop.kind = OP_TRANSFORM_MARKER;
                        xop.uid = op.uid;
                        for (int i = 0; i < 3; i++)
                            xop.pos[i] = plc.pos[i];
                        for (int i = 0; i < 4; i++)
                            xop.rot[i] = plc.rot[i];
                        xop.scale = plc.scale;
                        OpExtra xex;
                        xex.has_elevation = true;
                        xex.elevation = plc.elevation;
                        guest_send_op_req(xop, &xex);
                    } else {
                        write_marker_transform_native(data, m, op.pos, op.rot, op.scale, true, extra.elevation,
                                                      extra.has_elevation);
                    }
                    return;
                }
            }
        }
        // Already bound? Just update transform
        if (auto it = g_uid_to_slot.find(op.uid); it != g_uid_to_slot.end()) {
            if (void* m = find_native_marker_by_slot(data, it->second)) {
                write_marker_transform_native(data, m, op.pos, op.rot, op.scale, true, extra.elevation,
                                              extra.has_elevation);
                return;
            }
            unbind_uid(op.uid);
        }
        if (!o_CreateMarker || !valid_pos(op.pos) || !valid_rot(op.rot) || !valid_scale(op.scale))
            return;
        if (marker_pool_at_limit(data, "apply OP_CREATE_MARKER"))
            return;
        void* m = nullptr;
        // Preserve cloned per-act data (+0x28) and marker properties by cloning from source marker when available.
        if (extra.clone_src_uid != 0 && o_CloneMarker) {
            if (auto sit = g_uid_to_slot.find(extra.clone_src_uid); sit != g_uid_to_slot.end()) {
                if (void* src_m = find_native_marker_by_slot(data, sit->second))
                    m = o_CloneMarker(data, src_m);
            }
        }
        if (!m) {
            int32_t cid = resolve_or_create_class(data, op.class_id, op.key);
            if (cid < 0)
                return;
            int prev_act = native_current_act();
            int n_acts = native_num_acts(data);
            bool switched_act =
                a_SetEditAct && n_acts > 0 && (int)op.act < n_acts && prev_act >= 0 && (int)op.act != prev_act;
            if (switched_act)
                skg::cdecl_call<void>(a_SetEditAct, (int)op.act);
            m = o_CreateMarker(data, (int)cid, op.pos, op.rot, op.scale);
            if (switched_act)
                skg::cdecl_call<void>(a_SetEditAct, prev_act);
        }
        if (m && skg::readable(m, kMarkerSlotIdxOff + 4)) {
            uint32_t slot = skg::field<uint32_t>(m, kMarkerSlotIdxOff);
            bind_uid_slot(op.uid, slot);
            write_marker_transform_native(data, m, op.pos, op.rot, op.scale, true, extra.elevation,
                                          extra.has_elevation);
        }
        break;
    }
    case OP_DELETE_MARKER: {
        auto it = g_uid_to_slot.find(op.uid);
        if (it == g_uid_to_slot.end())
            return;
        void* m = find_native_marker_by_slot(data, it->second);
        unbind_uid(op.uid);
        if (m && o_DeleteMarker)
            o_DeleteMarker(data, m);
        break;
    }
    case OP_TRANSFORM_MARKER: {
        auto it = g_uid_to_slot.find(op.uid);
        if (it == g_uid_to_slot.end())
            return;
        if (void* m = find_native_marker_by_slot(data, it->second))
            write_marker_transform_native(data, m, op.pos, op.rot, op.scale, true, extra.elevation,
                                          extra.has_elevation);
        break;
    }
    case OP_ADD_ACT: {
        if (!o_AddAct)
            return;
        int cur = native_num_acts(data);
        if (cur < (int)kMaxActs) {
            int idx = std::clamp((int)op.act, 1, cur);
            o_AddAct(data, idx);
            if (g_editor_ui_refresh_fix) {
                if (a_AppMessageMgrGet) {
                    void* mm = skg::cdecl_call<void*>(a_AppMessageMgrGet);
                    if (mm && skg::readable(mm, 4))
                        skg::vcall<void>(mm, 0x14 / 4, 0x072BDB11u, (void*)nullptr, (void*)nullptr);
                }
                if (a_RefreshUI)
                    skg::cdecl_call<void>(a_RefreshUI);
            }
            if (a.actor_id != my_id() && a.actor_id != kNoOwner)
                throttled_feed(player_label(a.actor_id) + i18n::tr(" added an Act"));
        }
        break;
    }
    case OP_DELETE_ACT: {
        if (!o_DeleteAct)
            return;
        int cur = native_num_acts(data);
        if (cur > 1 && op.act < cur) {
            if (a_SetEditAct && native_current_act() >= cur - 1)
                skg::cdecl_call<void>(a_SetEditAct, cur - 2);
            o_DeleteAct(data, (int)op.act);
            if (g_editor_ui_refresh_fix) {
                if (a_AppMessageMgrGet) {
                    void* mm = skg::cdecl_call<void*>(a_AppMessageMgrGet);
                    if (mm && skg::readable(mm, 4))
                        skg::vcall<void>(mm, 0x14 / 4, 0x072BDB11u, (void*)nullptr, (void*)nullptr);
                }
                if (a_RefreshUI)
                    skg::cdecl_call<void>(a_RefreshUI);
            }
            if (a.actor_id != my_id() && a.actor_id != kNoOwner)
                throttled_feed(player_label(a.actor_id) + i18n::tr(" deleted an Act"));
        }
        break;
    }
    case OP_SET_CAPTAIN: {
        if (!o_SetCaptainAsset)
            return;
        if (op.key.v[0] || op.key.v[1] || op.key.v[2]) {
            o_SetCaptainAsset(data, op.key.v);
            if (g_editor_ui_refresh_fix) {
                if (a_AppMessageMgrGet) {
                    void* mm = skg::cdecl_call<void*>(a_AppMessageMgrGet);
                    if (mm && skg::readable(mm, 4))
                        skg::vcall<void>(mm, 0x14 / 4, 0x072BDB11u, (void*)nullptr, (void*)nullptr);
                }
                if (a_RefreshUI)
                    skg::cdecl_call<void>(a_RefreshUI);
            }
        }
        break;
    }
    default:
        break;
    }
}

static void reconcile_snapshot_native_now(void* data)
{
    if (!data)
        return;
    const DraftState* stp = is_ed_leader() ? (g_host.active() ? &g_host.state : nullptr)
                                           : (g_guest.synced ? &g_guest.state : nullptr);
    if (!stp)
        return;
    const DraftState& st = *stp;

    // 1. Reconcile act count
    bool ui_dirty = false;
    int have_acts = native_num_acts(data);
    while (have_acts < (int)st.num_acts && o_AddAct) {
        if (o_AddAct(data, have_acts) < 0)
            break;
        have_acts++;
        ui_dirty = true;
    }
    while (have_acts > (int)st.num_acts && have_acts > 1 && o_DeleteAct) {
        if (a_SetEditAct && native_current_act() >= have_acts - 1)
            skg::cdecl_call<void>(a_SetEditAct, have_acts - 2);
        o_DeleteAct(data, have_acts - 1);
        have_acts--;
        ui_dirty = true;
    }

    // 2. Reconcile captain asset
    if (o_SetCaptainAsset && (st.captain_key.v[0] || st.captain_key.v[1] || st.captain_key.v[2])) {
        if (native_captain_key(data) != st.captain_key) {
            o_SetCaptainAsset(data, st.captain_key.v);
            ui_dirty = true;
        }
    }
    if (ui_dirty && g_editor_ui_refresh_fix) {
        if (a_AppMessageMgrGet) {
            void* mm = skg::cdecl_call<void*>(a_AppMessageMgrGet);
            if (mm && skg::readable(mm, 4))
                skg::vcall<void>(mm, 0x14 / 4, 0x072BDB11u, (void*)nullptr, (void*)nullptr);
        }
        if (a_RefreshUI)
            skg::cdecl_call<void>(a_RefreshUI);
    }

    // 3. Reconcile markers: keep matching existing markers, create missing ones, delete extras
    auto local = scan_native_markers(data);
    std::unordered_map<uint32_t, NativeMarkerInfo> local_by_slot;
    for (const auto& info : local)
        local_by_slot[info.slot_idx] = info;

    std::unordered_map<uint32_t, uint32_t> new_uid_to_slot;
    std::unordered_map<uint32_t, uint32_t> new_slot_to_uid;

    // Pass A: keep already-bound slots whose class still matches
    for (const auto& [uid, m] : st.markers) {
        auto it = g_uid_to_slot.find(uid);
        if (it == g_uid_to_slot.end())
            continue;
        auto lit = local_by_slot.find(it->second);
        if (lit == local_by_slot.end() || new_slot_to_uid.count(it->second))
            continue;
        bool same_cls = (lit->second.class_id == m.class_id) ||
                        ((m.class_key.v[0] || m.class_key.v[1] || m.class_key.v[2]) &&
                         lit->second.class_key == m.class_key);
        if (!same_cls)
            continue;
        new_uid_to_slot[uid] = it->second;
        new_slot_to_uid[it->second] = uid;
        auto eit = st.marker_elevations.find(uid);
        write_marker_transform_native(data, lit->second.marker, m.pos, m.rot, m.scale, true,
                                      eit != st.marker_elevations.end() ? eit->second : 0.f,
                                      eit != st.marker_elevations.end());
    }

    // Pass B: match remaining snapshot markers to unbound local markers by class + near position (< 0.15 m)
    for (const auto& [uid, m] : st.markers) {
        if (new_uid_to_slot.count(uid))
            continue;
        uint32_t best_slot = 0xFFFFFFFFu;
        float best_d2 = 0.15f * 0.15f;
        for (const auto& [slot, info] : local_by_slot) {
            if (new_slot_to_uid.count(slot))
                continue;
            bool same_cls = (info.class_id == m.class_id) ||
                            ((m.class_key.v[0] || m.class_key.v[1] || m.class_key.v[2]) &&
                             info.class_key == m.class_key);
            if (!same_cls)
                continue;
            float dx = info.pos[0] - m.pos[0], dy = info.pos[1] - m.pos[1], dz = info.pos[2] - m.pos[2];
            float d2 = dx * dx + dy * dy + dz * dz;
            if (d2 < best_d2) {
                best_d2 = d2;
                best_slot = slot;
            }
        }
        if (best_slot != 0xFFFFFFFFu) {
            new_uid_to_slot[uid] = best_slot;
            new_slot_to_uid[best_slot] = uid;
            auto eit = st.marker_elevations.find(uid);
            write_marker_transform_native(data, local_by_slot[best_slot].marker, m.pos, m.rot, m.scale, true,
                                          eit != st.marker_elevations.end() ? eit->second : 0.f,
                                          eit != st.marker_elevations.end());
        }
    }

    // Pass C: delete unbound local markers not in host snapshot
    for (const auto& [slot, info] : local_by_slot) {
        if (new_slot_to_uid.count(slot))
            continue;
        if (o_DeleteMarker && info.marker)
            o_DeleteMarker(data, info.marker);
    }

    // Pass D: create missing markers from host snapshot in each marker's owning act (BUG-1790 GAW-09)
    int prev_act = native_current_act();
    int cur_act = prev_act;
    int n_acts = native_num_acts(data);
    for (const auto& [uid, m] : st.markers) {
        if (new_uid_to_slot.count(uid) || !o_CreateMarker)
            continue;
        if (marker_pool_at_limit(data, "reconcile snapshot"))
            break;
        int32_t cid = resolve_or_create_class(data, m.class_id, m.class_key);
        if (cid < 0)
            continue;
        if (a_SetEditAct && n_acts > 0 && (int)m.act < n_acts && cur_act >= 0 && (int)m.act != cur_act) {
            skg::cdecl_call<void>(a_SetEditAct, (int)m.act);
            cur_act = (int)m.act;
        }
        void* created = o_CreateMarker(data, (int)cid, m.pos, m.rot, m.scale);
        if (created && skg::readable(created, kMarkerSlotIdxOff + 4)) {
            uint32_t slot = skg::field<uint32_t>(created, kMarkerSlotIdxOff);
            new_uid_to_slot[uid] = slot;
            new_slot_to_uid[slot] = uid;
            auto eit = st.marker_elevations.find(uid);
            write_marker_transform_native(data, created, m.pos, m.rot, m.scale, true,
                                          eit != st.marker_elevations.end() ? eit->second : 0.f,
                                          eit != st.marker_elevations.end());
        }
    }
    if (a_SetEditAct && prev_act >= 0 && cur_act != prev_act)
        skg::cdecl_call<void>(a_SetEditAct, prev_act);

    g_uid_to_slot = std::move(new_uid_to_slot);
    g_slot_to_uid = std::move(new_slot_to_uid);
}

static void restore_deleted_act_now(void* data, const NativeJob& job);

static void drain_native_jobs_task(void*)
{
    g_native_drain_queued = false;
    if (!in_edit_mode()) {
        g_native_jobs.clear();
        return;
    }
    // Wait until ScenarioLoader (0x015ACC30) finishes initial async model baking (state == 4) before running
    // ClearScene / RebuildScene / TerraformApplyChanges, otherwise 0x00EF01C0 dereferences freed objects (BUG-1739).
    if (!scenario_loader_ready())
        return;
    void* data = scenario_data();
    if (!data)
        return;
    callguard::Hold applying(g_applying);
    while (!g_native_jobs.empty()) {
        NativeJob job = std::move(g_native_jobs.front());
        g_native_jobs.pop_front();
        switch (job.kind) {
        case NativeJobKind::ReconcileSnapshot:
            reconcile_snapshot_native_now(data);
            break;
        case NativeJobKind::ApplyOp:
            apply_op_native_now(data, job.applied, job.op_extra);
            break;
        case NativeJobKind::ApplyPreview: {
            if (!wire::adv_editor::valid_pos(job.preview.pos) || !wire::adv_editor::valid_rot(job.preview.rot) ||
                !wire::adv_editor::valid_scale(job.preview.scale))
                break;
            auto it = g_uid_to_slot.find(job.preview.uid);
            if (it != g_uid_to_slot.end()) {
                if (void* m = find_native_marker_by_slot(data, it->second))
                    write_marker_transform_native(data, m, job.preview.pos, job.preview.rot, job.preview.scale, false,
                                                  job.preview_elevation, job.has_preview_elevation);
            }
            break;
        }
        case NativeJobKind::DeleteSlot: {
            if (void* m = find_native_marker_by_slot(data, job.slot_idx))
                if (o_DeleteMarker)
                    o_DeleteMarker(data, m);
            break;
        }
        case NativeJobKind::RestoreDeletedAct:
            restore_deleted_act_now(data, job);
            break;
        case NativeJobKind::ApplyResourceBlob: {
            // BUG-1816 (GD-49): Never reload the scene out from under an active local drag; defer until release.
            bool tp_waiting = false;
            for (const auto& j : g_native_jobs)
                if (j.kind == NativeJobKind::EnterTestPlay) {
                    tp_waiting = true;
                    break;
                }
            if (!tp_waiting && !(is_ed_leader() && job.actor_id == my_id()) && local_drag_active() &&
                job.session_id != 0) {
                g_deferred_blobs.enqueue(job.session_id, adv_editor_ext::BLOB_RESOURCE, job.actor_id,
                                         std::move(job.blob), job.has_base_rev, job.base_rev);
                break;
            }
            apply_scenario_resource_blob(data, job.blob, job.actor_id, job.rebroadcast_merged, job.preserve_markers,
                                         job.has_base_rev, job.base_rev);
            break;
        }
        case NativeJobKind::ApplyTerraformBlob: {
            bool tp_waiting = false;
            for (const auto& j : g_native_jobs)
                if (j.kind == NativeJobKind::EnterTestPlay) {
                    tp_waiting = true;
                    break;
                }
            if (!tp_waiting && !(is_ed_leader() && job.actor_id == my_id()) && local_drag_active() &&
                job.session_id != 0) {
                g_deferred_blobs.enqueue(job.session_id, adv_editor_ext::BLOB_TERRAFORM, job.actor_id,
                                         std::move(job.blob), job.has_base_rev, job.base_rev);
                break;
            }
            apply_terraform_props_blob(job.blob, job.actor_id);
            break;
        }
        case NativeJobKind::EnterTestPlay: {
            // BUG-1871: Flush any deferred BLOB_RESOURCE / BLOB_TERRAFORM right before entering Test Play
            // (even if local_drag_active() was just clearing) so Follower Test Play never starts with stale terrain/props.
            if (!g_deferred_blobs.empty()) {
                uint32_t cur_sid = is_ed_leader() ? (g_host.active() ? g_host.state.session_id : 0u)
                                                  : (g_guest.synced ? g_guest.state.session_id : 0u);
                auto ready = g_deferred_blobs.take_ready(false);
                for (auto& b : ready) {
                    if (cur_sid == 0 || b.session_id != cur_sid)
                        continue;
                    if (b.blob_kind == adv_editor_ext::BLOB_TERRAFORM)
                        apply_terraform_props_blob(b.bytes, b.actor_id);
                    else
                        apply_scenario_resource_blob(data, b.bytes, b.actor_id, is_ed_leader(), true, b.has_base_rev,
                                                     b.base_rev);
                }
            }
            drain_outgoing_blobs(true);
            if (o_SwitchToPlayMode) {
                if (void* sm = scenario_mode()) {
                    o_SwitchToPlayMode(sm, 0u);
                    g_test_plays++;
                }
            }
            break;
        }
        case NativeJobKind::HandleHelloSync: {
            if (!is_ed_leader() || job.actor_id == my_id() || job.actor_id == kNoOwner)
                break;
            wire::Key3 dk = current_draft_key();
            if (job.hello.hdr.draft_key != dk && !GuestEditor::is_empty_key(job.hello.hdr.draft_key))
                break;
            host_ensure_session(data, job.actor_id);
            if (!g_host.active())
                break;
            std::vector<wire::adv_editor::OpApplied> delta;
            std::vector<OpExtra> delta_extras;
            if (job.hello.hdr.session_id == g_host.state.session_id && job.hello.last_rev > 0 &&
                g_host.ops_since(job.hello.last_rev, delta, &delta_extras)) {
                for (size_t i = 0; i < delta.size(); i++) {
                    OpAppliedWithExtra msg{delta[i], i < delta_extras.size() ? delta_extras[i] : OpExtra{}};
                    send_to_peer(job.actor_id, wire::adv_editor::K_OP_APPLIED, msg, true);
                }
            } else {
                send_snapshot_to_peer(job.actor_id, job.hello.hdr.draft_key != g_host.state.draft_key);
            }
            break;
        }
        case NativeJobKind::SendSnapshotToPeer: {
            if (!is_ed_leader() || !g_host.active() || job.actor_id == my_id() || job.actor_id == kNoOwner)
                break;
            send_snapshot_to_peer(job.actor_id, job.force_terraform);
            break;
        }
        case NativeJobKind::ApplyMeta: {
            apply_adventure_meta_native(data, job.meta);
            break;
        }
        }
    }
}

static void queue_native_job(NativeJob job)
{
    g_native_jobs.push_back(std::move(job));
    if (!g_native_drain_queued && scenario_loader_ready() && H) {
        g_native_drain_queued = true;
        H->run_outside_frame(drain_native_jobs_task, nullptr);
    }
}

static void queue_snap_back_marker(const wire::adv_editor::MarkerRec& m, float elevation = 0.f,
                                   bool has_elevation = false)
{
    NativeJob job;
    job.kind = NativeJobKind::ApplyOp;
    job.applied.op.kind = wire::adv_editor::OP_TRANSFORM_MARKER;
    job.applied.op.uid = m.uid;
    for (int i = 0; i < 3; i++)
        job.applied.op.pos[i] = m.pos[i];
    for (int i = 0; i < 4; i++)
        job.applied.op.rot[i] = m.rot[i];
    job.applied.op.scale = m.scale;
    job.op_extra.has_elevation = has_elevation;
    job.op_extra.elevation = elevation;
    queue_native_job(std::move(job));
}

// ---------------- Session Lifecycle ----------------
static void send_session_reset_to_peer(uint8_t peer, const wire::Key3& dk, uint32_t new_session_id)
{
    if (!is_ed_leader() || !connected() || peer == my_id())
        return;
    if (is_host() && !peer_reads_editor(peer))
        return;
    wire::adv_editor::HelloSync rst{{dk, new_session_id}, 0};
    send_to_peer(peer, wire::adv_editor::K_HELLO_SYNC, rst, true);
}

static void broadcast_session_reset(const wire::Key3& dk, uint32_t new_session_id, uint8_t except = 0xFF)
{
    if (!is_ed_leader() || !connected())
        return;
    wire::adv_editor::HelloSync rst{{dk, new_session_id}, 0};
    broadcast_editor(wire::adv_editor::K_HELLO_SYNC, rst, true, except);
}

static void guest_send_hello_sync(const wire::Key3& local_dk)
{
    g_last_hello_sent = g_now;
    wire::adv_editor::HelloSync hs;
    hs.hdr = {g_guest.effective_draft_key(local_dk), g_guest.state.session_id};
    hs.last_rev = g_guest.state.rev;
    send_to_peer(ed_leader_peer(), wire::adv_editor::K_HELLO_SYNC, hs, true);
}

static bool has_pending_test_play_job()
{
    for (const auto& j : g_native_jobs)
        if (j.kind == NativeJobKind::EnterTestPlay)
            return true;
    return false;
}

static void clear_local_editor_bindings(bool preserve_test_play_jobs = false, bool preserve_terraform_dirty = false,
                                        bool preserve_undo_barrier = false)
{
    bool keep_barrier = preserve_undo_barrier && (g_last_remote_blob_rev > 0 || native_history_nonempty());
    g_uid_to_slot.clear();
    g_slot_to_uid.clear();
    g_pending_local_creates.clear();
    g_leader_open_creates.clear();
    g_follower_staged_creates.clear();
    g_pending_undo_ops.clear();
    g_restore_lock_captain_valid = false;
    g_dirty_xforms.clear();
    g_drag_leases.clear();
    g_sel_leases.clear();
    g_undo_router.clear();
    g_last_remote_blob_rev = 0;
    if (keep_barrier)
        note_remote_editor_commit();
    g_deferred_blobs.clear();
    g_blob_assembler.reset();
    g_last_local_blob_crc.clear();
    // BUG-1790 (GAW-07): Keep pending blob-apply + EnterTestPlay jobs intact across a session_id==0 reset
    // when Test Play is already queued so followers still apply the final resource blob and enter Play Mode.
    if (preserve_test_play_jobs && has_pending_test_play_job()) {
        std::deque<NativeJob> kept;
        for (auto& j : g_native_jobs) {
            if (j.kind == NativeJobKind::ApplyResourceBlob || j.kind == NativeJobKind::ApplyTerraformBlob ||
                j.kind == NativeJobKind::EnterTestPlay)
                kept.push_back(std::move(j));
        }
        g_native_jobs = std::move(kept);
    } else {
        g_native_jobs.clear();
    }
    g_blob_out_queues.clear();
    if (!preserve_terraform_dirty) {
        g_terraform_dirty = false;
        g_last_terraform_data = nullptr;
    }
}

static bool guest_handle_session_reset(const wire::adv_editor::DraftHeader& hdr, const wire::Key3& local_dk)
{
    if (!g_guest.on_session_reset(hdr, local_dk))
        return false;
    clear_local_editor_bindings(hdr.session_id == 0, false, hdr.session_id != 0);
    g_last_hello_sent = -1e9;
    H->log(M, SK_INFO, "adv_editor: follower session reset (new_session=%08X draft=%08X)", hdr.session_id,
           hdr.draft_key.v[0]);
    if (hdr.session_id != 0)
        guest_send_hello_sync(local_dk);
    return true;
}

static void reset_state(const char* why, bool notify_peers = true, bool preserve_terraform_dirty = false)
{
    if (notify_peers && is_ed_leader() && g_host.active() && connected())
        broadcast_session_reset(g_host.state.draft_key, 0);
    if (g_host.active() || g_guest.synced || !g_uid_to_slot.empty())
        H->log(M, SK_INFO, "adv_editor: reset (%s)", why);
    g_host.reset();
    g_guest.reset();
    clear_local_editor_bindings(false, preserve_terraform_dirty);
    g_ed_leader_id = adventure::kNoLeader;
    g_last_data = nullptr;
    g_last_local_dk = {};
}

static void host_ensure_session(void* data, uint8_t skip_reset_peer)
{
    wire::Key3 dk = current_draft_key();
    if (g_host.active() && g_last_data == data && g_host.state.draft_key == dk)
        return;
    bool same_draft_save = (g_last_data == data);
    bool had_active = g_host.active();
    wire::Key3 prev_dk = had_active ? g_host.state.draft_key : wire::Key3{};
    if (!same_draft_save && data != g_last_terraform_data) {
        g_terraform_dirty = false;
        g_last_terraform_data = nullptr;
    }
    uint32_t prev_sid = g_host.state.session_id;
    bool keep_barrier = (same_draft_save || had_active) && (g_last_remote_blob_rev > 0 || native_history_nonempty());
    g_uid_to_slot.clear();
    g_slot_to_uid.clear();
    g_leader_open_creates.clear();
    g_follower_staged_creates.clear();
    g_pending_undo_ops.clear();
    g_dirty_xforms.clear();
    g_drag_leases.clear();
    g_sel_leases.clear();
    g_undo_router.clear();
    g_last_remote_blob_rev = 0;
    if (keep_barrier)
        note_remote_editor_commit();
    g_deferred_blobs.clear();
    g_last_local_blob_crc.clear();

    auto native_markers = scan_native_markers(data);
    std::vector<wire::adv_editor::MarkerRec> recs;
    std::unordered_map<uint32_t, float> initial_elevs;
    recs.reserve(native_markers.size());
    uint32_t next_id = 1;
    for (const auto& info : native_markers) {
        wire::adv_editor::MarkerRec r;
        r.uid = next_id++;
        r.class_id = info.class_id;
        r.class_key = info.class_key;
        r.act = info.act;
        for (int i = 0; i < 3; i++)
            r.pos[i] = info.pos[i];
        for (int i = 0; i < 4; i++)
            r.rot[i] = info.rot[i];
        r.scale = info.scale;
        recs.push_back(r);
        initial_elevs[r.uid] = info.elevation;
        bind_uid_slot(r.uid, info.slot_idx);
    }
    uint32_t sid = 0;
    do {
        sid = next_nonzero(g_session_nonce);
    } while (sid == prev_sid);
    g_host.max_markers = ga_marker_cap();
    g_host.start_session(dk, sid, (uint8_t)native_num_acts(data), (uint8_t)native_current_act(),
                         native_captain_key(data), recs, my_id());
    g_host.state.marker_elevations = std::move(initial_elevs);
    g_last_data = data;
    // On Host Save / Save-As, migrate all election peers from prev_k -> ek together so no guest splits off (BUG-1739).
    if (is_host() && g_editor_full_fix && same_draft_save) {
        wire::Key3 ek = election_key_for(dk);
        wire::Key3 prev_k;
        if (g_ed_election.group_of(0, prev_k) && prev_k != ek) {
            g_ed_election.migrate_group(prev_k, ek);
            broadcast_session_reset(dk, sid, skip_reset_peer);
            host_broadcast_ed_leader_for(ek);
            H->log(M, SK_INFO, "adv_editor: host session %08X migrated draft (%08X -> %08X, markers=%zu acts=%u)",
                   sid, prev_k.v[0], ek.v[0], recs.size(), g_host.state.num_acts);
            return;
        }
    } else if (is_guest() && is_ed_leader() && g_editor_full_fix && same_draft_save && had_active &&
               host_reads_editor()) {
        // BUG-1790 (GAW-08): Elected Guest Leader saved / Save-As'd the shared draft; send K_ED_PRESENCE with
        // prev_draft_key so Host migrates the entire election group prev_ek -> ek before relaying session reset.
        wire::Key3 prev_ek = election_key_for(prev_dk);
        wire::Key3 ek = election_key_for(dk);
        if (prev_ek != ek) {
            g_ed_presence_active = true;
            g_ed_presence_dk = ek;
            g_ed_last_presence = g_now;
            adv_editor_ext::EdPresence p{dk, 1u, true, prev_dk};
            send_direct_u8(0, adv_editor_ext::K_ED_PRESENCE, p, true);
            broadcast_session_reset(dk, sid, skip_reset_peer);
            H->log(M, SK_INFO,
                   "adv_editor: guest leader session %08X migrated draft (%08X -> %08X, markers=%zu acts=%u)",
                   sid, prev_ek.v[0], ek.v[0], recs.size(), g_host.state.num_acts);
            return;
        }
    }
    H->log(M, SK_INFO, "adv_editor: host session %08X started (draft=%08X markers=%zu acts=%u)",
           sid, dk.v[0], recs.size(), g_host.state.num_acts);
    broadcast_session_reset(dk, sid, skip_reset_peer);
}

// ---------------- Local Op Submission (Leader direct / Follower K_OP_REQ) ----------------
static bool host_commit_and_broadcast(uint8_t actor, uint32_t client_op_id, const wire::adv_editor::OpData& req,
                                      bool apply_native_on_host, wire::adv_editor::OpApplied* out_applied = nullptr,
                                      wire::adv_editor::OpReject* out_reject = nullptr,
                                      const std::vector<uint8_t>* pre_delete_blob = nullptr,
                                      const OpExtra* req_extra = nullptr, OpExtra* out_applied_extra = nullptr)
{
    if (apply_native_on_host && req.kind == wire::adv_editor::OP_CREATE_MARKER) {
        if (void* data = scenario_data(); data && marker_pool_at_limit(data, "commit OP_CREATE_MARKER")) {
            wire::adv_editor::OpReject reject;
            reject.hdr = {g_host.state.draft_key, g_host.state.session_id};
            reject.client_op_id = client_op_id;
            reject.reason = wire::adv_editor::REJECT_LIMIT;
            reject.holder_id = kNoOwner;
            reject.uid = req.uid;
            if (out_reject)
                *out_reject = reject;
            if (actor != my_id())
                send_to_peer(actor, wire::adv_editor::K_OP_REJECT, reject, true);
            return false;
        }
    }
    wire::adv_editor::OpApplied applied;
    wire::adv_editor::OpReject reject;
    OpExtra applied_extra;
    std::vector<uint8_t> restore_blob;
    if (!g_host.apply_op(actor, client_op_id, req, g_now, applied, reject, pre_delete_blob, &restore_blob, req_extra,
                         &applied_extra)) {
        if (out_reject)
            *out_reject = reject;
        if (actor != my_id())
            send_to_peer(actor, wire::adv_editor::K_OP_REJECT, reject, true);
        else
            throttled_feed(std::string("Adventure Editor: ") + reject_name(reject.reason));
        return false;
    }
    if (actor != my_id())
        note_remote_editor_commit();
    if (apply_native_on_host && restore_blob.empty()) {
        NativeJob job;
        job.kind = NativeJobKind::ApplyOp;
        job.applied = applied;
        job.op_extra = applied_extra;
        queue_native_job(std::move(job));
    }
    OpAppliedWithExtra wire_msg{applied, applied_extra};
    broadcast_editor(wire::adv_editor::K_OP_APPLIED, wire_msg, true);
    g_ops_tx++;
    if (!restore_blob.empty()) {
        // Only the editor leader can delete an act. Its Undo runs in the
        // native drain, so no other edit can race between commit and reload.
        apply_scenario_resource_blob(scenario_data(), restore_blob, actor, true);
    }
    if (out_applied)
        *out_applied = applied;
    if (out_applied_extra)
        *out_applied_extra = applied_extra;
    return true;
}

static void notify_undo_blocked()
{
    throttled_feed(i18n::tr(
        "Undo blocked: a teammate committed newer changes (undoing locally would overwrite their work)"));
}

// Queue the intent only. Keep both history stacks and the draft untouched
// until the native loader is ready and preceding marker operations have drained.
static bool queue_deleted_act_restore()
{
    if (!g_host.matches_act_restore_target(g_host.state.session_id, g_host.state.rev)) {
        notify_undo_blocked();
        return false;
    }
    NativeJob job;
    job.kind = NativeJobKind::RestoreDeletedAct;
    job.session_id = g_host.state.session_id;
    job.base_rev = g_host.state.rev;
    queue_native_job(std::move(job));
    return true;
}

static void restore_deleted_act_now(void* data, const NativeJob& job)
{
    if (!is_ed_leader() || !g_host.matches_act_restore_target(job.session_id, job.base_rev) || is_native_history_open() ||
        g_undo_router.peek_undo(g_host.undo_depth(my_id()), true) != UndoRoute::Synced) {
        notify_undo_blocked();
        return;
    }
    if (!g_host.can_restore_act(job.session_id, job.base_rev)) {
        remember_act_resource(data);
        if (!g_host.can_restore_act(job.session_id, job.base_rev)) {
            notify_undo_blocked();
            return;
        }
    }
    wire::adv_editor::OpData undo;
    undo.kind = wire::adv_editor::OP_UNDO;
    if (host_commit_and_broadcast(my_id(), 0, undo, false))
        g_undo_router.consume_undo(UndoRoute::Synced);
}

static uint32_t guest_send_op_req(const wire::adv_editor::OpData& op, const OpExtra* extra)
{
    if (!g_guest.synced)
        return 0;
    uint32_t cid = ++g_client_op_seq;
    if (cid == 0)
        cid = ++g_client_op_seq;
    wire::adv_editor::OpReq req;
    req.hdr = {g_guest.state.draft_key, g_guest.state.session_id};
    req.client_op_id = cid;
    req.op = op;
    OpReqWithExtra wire_req{req, extra ? *extra : OpExtra{}};
    send_to_peer(ed_leader_peer(), wire::adv_editor::K_OP_REQ, wire_req, true);
    g_ops_tx++;
    return cid;
}

static void request_lease_local(uint32_t uid, uint8_t action, bool allow_preempt = false)
{
    using namespace wire::adv_editor;
    if (uid == 0 || !connected())
        return;
    const uint8_t me = my_id();
    if (is_ed_leader() && g_host.active()) {
        uint8_t holder = kNoOwner;
        uint8_t preempted = kNoOwner;
        if (action == LEASE_RELEASE) {
            if (g_host.leases.release(uid, me)) {
                LeaseMsg lm{{g_host.state.draft_key, g_host.state.session_id}, LEASE_RELEASE, uid, me, 0};
                broadcast_editor(K_LEASE, lm, true);
                g_leases_tx++;
            }
        } else {
            if (g_host.leases.acquire_or_renew(uid, me, g_now, kLeaseTtlSec, &holder, allow_preempt, &preempted)) {
                if (preempted != kNoOwner && preempted != me) {
                    LeaseMsg deny{{g_host.state.draft_key, g_host.state.session_id}, LEASE_DENY, uid, me,
                                  (uint32_t)(kLeaseTtlSec * 1000.0)};
                    send_to_peer(preempted, K_LEASE, deny, true);
                    throttled_feed(std::string(i18n::tr("Adventure Editor: overrode lease held by ")) +
                                   player_label(preempted));
                }
                LeaseMsg lm{{g_host.state.draft_key, g_host.state.session_id}, LEASE_GRANT, uid, me,
                            (uint32_t)(kLeaseTtlSec * 1000.0)};
                broadcast_editor(K_LEASE, lm, true);
                g_leases_tx++;
            } else if (holder == kNoOwner) {
                throttled_feed(i18n::tr("Adventure Editor: lease limit reached (max 16 markers)"));
            }
        }
    } else if (is_ed_follower() && g_guest.synced) {
        LeaseMsg lm{{g_guest.state.draft_key, g_guest.state.session_id}, action, uid, me,
                    action == LEASE_RELEASE ? 0u : (uint32_t)(kLeaseTtlSec * 1000.0)};
        send_to_peer(ed_leader_peer(), K_LEASE, lm, true);
        g_leases_tx++;
    }
}

static void flush_deferred_blobs()
{
    if (!in_edit_mode() || local_drag_active() || g_deferred_blobs.empty())
        return;
    uint32_t cur_sid = is_ed_leader() ? (g_host.active() ? g_host.state.session_id : 0u)
                                      : (g_guest.synced ? g_guest.state.session_id : 0u);
    auto ready = g_deferred_blobs.take_ready(false);
    for (auto& b : ready) {
        if (cur_sid == 0 || b.session_id != cur_sid)
            continue;
        NativeJob job;
        job.kind = (b.blob_kind == adv_editor_ext::BLOB_TERRAFORM) ? NativeJobKind::ApplyTerraformBlob
                                                                   : NativeJobKind::ApplyResourceBlob;
        job.actor_id = b.actor_id;
        job.session_id = b.session_id;
        job.rebroadcast_merged = (is_ed_leader() && b.blob_kind == adv_editor_ext::BLOB_RESOURCE);
        job.preserve_markers = true;
        job.has_base_rev = b.has_base_rev;
        job.base_rev = b.base_rev;
        job.blob = std::move(b.bytes);
        queue_native_job(std::move(job));
    }
}

static void release_all_drag_leases()
{
    for (uint32_t uid : g_drag_leases.take_all())
        request_lease_local(uid, wire::adv_editor::LEASE_RELEASE);
    flush_deferred_blobs();
}

static void release_settled_drag_leases(double now)
{
    for (uint32_t uid : g_drag_leases.take_settled(now))
        request_lease_local(uid, wire::adv_editor::LEASE_RELEASE);
    flush_deferred_blobs();
}

// SGA-17: Fold a same-gesture transform (Paste cursor reposition or palette drop drag) directly into
// the matching OP_CREATE_MARKER undo entry so 1 Paste = 1 Undo entry (and Redo recreates at P_new).
static bool host_fold_open_create_transform(uint8_t actor, const wire::adv_editor::OpData& xop,
                                            const OpExtra& xex)
{
    wire::adv_editor::OpApplied applied;
    if (!g_host.fold_open_create_transform(actor, xop, xex, applied))
        return false;
    OpAppliedWithExtra wire_msg{applied, xex};
    broadcast_editor(wire::adv_editor::K_OP_APPLIED, wire_msg, true);
    g_ops_tx++;
    return true;
}

static void flush_follower_staged_creates()
{
    if (!is_ed_follower() || !g_guest.synced || g_follower_staged_creates.empty())
        return;
    for (auto& [slot_idx, sc] : g_follower_staged_creates) {
        uint32_t cid = guest_send_op_req(sc.op, &sc.extra);
        if (cid != 0) {
            g_pending_local_creates.add(cid, slot_idx);
            g_undo_router.mark_synced_gesture();
        }
    }
    g_follower_staged_creates.clear();
}

static bool flush_dirty_transforms(bool force_all)
{
    bool flushed = false;
    for (auto it = g_dirty_xforms.begin(); it != g_dirty_xforms.end();) {
        const PendingTransform& pt = it->second;
        if (!force_all && (g_now - pt.last_touch < kTransformFlushIdleSec)) {
            ++it;
            continue;
        }
        wire::adv_editor::OpData op;
        op.kind = wire::adv_editor::OP_TRANSFORM_MARKER;
        op.uid = pt.uid;
        for (int i = 0; i < 3; i++)
            op.pos[i] = pt.pos[i];
        for (int i = 0; i < 4; i++)
            op.rot[i] = pt.rot[i];
        op.scale = pt.scale;
        OpExtra extra;
        extra.has_elevation = true;
        extra.elevation = pt.elevation;
        if (is_ed_leader() && g_host.active()) {
            const bool folded = (g_leader_open_creates.count(pt.uid) != 0) &&
                                host_fold_open_create_transform(my_id(), op, extra);
            if (!folded)
                host_commit_and_broadcast(my_id(), 0, op, false, nullptr, nullptr, nullptr, &extra);
        } else if (is_ed_follower() && g_guest.synced) {
            guest_send_op_req(op, &extra);
        }
        g_drag_leases.on_transform_flushed(pt.uid, g_now);
        flushed = true;
        it = g_dirty_xforms.erase(it);
    }
    return flushed;
}

// ---------------- Native Game Hooks ----------------
static bool hooks_active()
{
    return !g_applying && g_shared_editor_fix && connected() && in_edit_mode() &&
           (is_ed_leader() ? g_host.active() : g_guest.synced);
}

// P2-08: Gate marker pool limit at UI placement/clone entry instead of returning nullptr from
// CreateMarker/CloneMarker (whose callers dereference 0x00000228 inside FindMarkerObj 0x00F3D620).
static bool SK_THISCALL h_CanPlaceClass(void* data, int class_id)
{
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (game::on_main() && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 0u; // place
        ev.prop_count = static_cast<uint32_t>(native_occupied_marker_slots(data));
        ev.scale = 1.f;
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev) == SC_HOOK_BLOCK)
            return false;
    }
    if (game::on_main() && hooks_active()) {
        size_t limit = ga_marker_cap();
        size_t occupied = native_occupied_marker_slots(data, &limit);
        if (!can_enter_marker_placement(true, class_id, occupied, limit)) {
            const bool quiet = (a_CanPlacePaletteRet != 0 && caller == a_CanPlacePaletteRet);
            (void)marker_pool_at_limit(data, "CanPlaceClass", quiet);
            return false;
        }
    }
    return o_CanPlaceClass ? o_CanPlaceClass(data, class_id) : false;
}

static bool SK_THISCALL h_CanCloneObject(void* data, void* obj)
{
    if (game::on_main() && hooks_active()) {
        size_t limit = ga_marker_cap();
        size_t occupied = native_occupied_marker_slots(data, &limit);
        if (!can_enter_marker_clone(true, occupied, limit)) {
            (void)marker_pool_at_limit(data, "CanCloneObject", false);
            return false;
        }
    }
    return o_CanCloneObject ? o_CanCloneObject(data, obj) : false;
}

static void* SK_THISCALL h_CreateMarker(void* data, int class_id, const float* pos, const float* rot, float scale)
{
    if (game::on_main() && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 0u; // place
        ev.prop_count = static_cast<uint32_t>(native_occupied_marker_slots(data));
        ev.scale = scale;
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev);
        if (rc == SC_HOOK_MODIFIED && std::isfinite(ev.scale) && ev.scale > 0.f)
            scale = ev.scale;
    }
    if (!hooks_active())
        return o_CreateMarker(data, class_id, pos, rot, scale);

    void* created = nullptr;
    {
        callguard::Depth create_depth(g_in_create_depth);
        created = o_CreateMarker(data, class_id, pos, rot, scale);
    }
    if (!created)
        return nullptr;

    NativeMarkerInfo info;
    if (!read_marker_info(data, created, info))
        return created;

    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_CREATE_MARKER;
    op.uid = 0;
    op.class_id = info.class_id;
    op.key = info.class_key;
    op.act = (uint8_t)std::clamp(native_current_act(), 0, (int)wire::adv_editor::kMaxActs - 1);
    for (int i = 0; i < 3; i++)
        op.pos[i] = info.pos[i];
    for (int i = 0; i < 4; i++)
        op.rot[i] = info.rot[i];
    op.scale = info.scale;

    OpExtra extra;
    extra.has_elevation = true;
    extra.elevation = info.elevation;

    if (is_ed_leader()) {
        wire::adv_editor::OpApplied applied;
        if (host_commit_and_broadcast(my_id(), 0, op, false, &applied, nullptr, nullptr, &extra)) {
            bind_uid_slot(applied.op.uid, info.slot_idx);
            if (is_native_history_open())
                g_leader_open_creates.insert(applied.op.uid);
            g_undo_router.mark_synced_gesture();
        }
    } else if (is_ed_follower()) {
        if (is_native_history_open()) {
            g_follower_staged_creates[info.slot_idx] = {info.slot_idx, op, extra};
            g_undo_router.mark_synced_gesture();
        } else {
            uint32_t cid = guest_send_op_req(op, &extra);
            if (cid != 0) {
                g_pending_local_creates.add(cid, info.slot_idx);
                g_undo_router.mark_synced_gesture();
            }
        }
    }
    return created;
}

static void* SK_THISCALL h_CloneMarker(void* data, void* src_marker)
{
    if (!hooks_active())
        return o_CloneMarker(data, src_marker);

    uint32_t src_uid = marker_ptr_to_uid(data, src_marker);
    void* created = nullptr;
    {
        callguard::Depth create_depth(g_in_create_depth);
        created = o_CloneMarker(data, src_marker);
    }
    if (!created)
        return nullptr;

    NativeMarkerInfo info;
    if (!read_marker_info(data, created, info))
        return created;

    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_CREATE_MARKER;
    op.uid = 0;
    op.class_id = info.class_id;
    op.key = info.class_key;
    op.act = (uint8_t)std::clamp(native_current_act(), 0, (int)wire::adv_editor::kMaxActs - 1);
    for (int i = 0; i < 3; i++)
        op.pos[i] = info.pos[i];
    for (int i = 0; i < 4; i++)
        op.rot[i] = info.rot[i];
    op.scale = info.scale;

    OpExtra extra;
    extra.has_elevation = true;
    extra.elevation = info.elevation;
    extra.clone_src_uid = src_uid;

    if (is_ed_leader()) {
        wire::adv_editor::OpApplied applied;
        if (host_commit_and_broadcast(my_id(), 0, op, false, &applied, nullptr, nullptr, &extra)) {
            bind_uid_slot(applied.op.uid, info.slot_idx);
            if (is_native_history_open())
                g_leader_open_creates.insert(applied.op.uid);
            g_undo_router.mark_synced_gesture();
        }
    } else if (is_ed_follower()) {
        if (is_native_history_open()) {
            g_follower_staged_creates[info.slot_idx] = {info.slot_idx, op, extra};
            g_undo_router.mark_synced_gesture();
        } else {
            uint32_t cid = guest_send_op_req(op, &extra);
            if (cid != 0) {
                g_pending_local_creates.add(cid, info.slot_idx);
                g_undo_router.mark_synced_gesture();
            }
        }
    }
    return created;
}

static void SK_THISCALL h_DeleteMarker(void* data, void* marker)
{
    if (game::on_main() && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 3u; // delete
        ev.prop_count = static_cast<uint32_t>(native_occupied_marker_slots(data));
        ev.scale = 1.f;
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev) == SC_HOOK_BLOCK)
            return;
    }
    if (!hooks_active()) {
        o_DeleteMarker(data, marker);
        return;
    }
    NativeMarkerInfo info;
    if (!read_marker_info(data, marker, info)) {
        o_DeleteMarker(data, marker);
        return;
    }
    auto it = g_slot_to_uid.find(info.slot_idx);
    if (it == g_slot_to_uid.end()) {
        // Invalid Paste (0x00F00484) or quick invalid drop (0x00F03652) deleting a Follower's staged
        // or in-flight local create before K_OP_APPLIED arrives.
        if (is_ed_follower()) {
            if (g_follower_staged_creates.erase(info.slot_idx) > 0) {
                if (g_follower_staged_creates.empty() && is_native_history_open()) {
                    g_undo_router.on_cancel_history();
                    g_undo_router.mark_cancel_only();
                }
            } else {
                g_pending_local_creates.mark_cancelled_by_slot(info.slot_idx);
            }
        }
        o_DeleteMarker(data, marker);
        return;
    }
    uint32_t uid = it->second;
    const LeaseTable& lt = is_ed_leader() ? g_host.leases : g_guest.leases;
    if (!lt.can_edit(my_id(), uid, g_now)) {
        if (is_native_history_open())
            g_undo_router.mark_cancel_only();
        throttled_feed("Adventure Editor: marker is locked by " + player_label(lt.holder_of(uid, g_now)));
        return;
    }
    g_dirty_xforms.erase(uid);
    g_drag_leases.forget(uid);

    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_DELETE_MARKER;
    op.uid = uid;
    if (is_ed_leader()) {
        // SGA-17: Leader invalid Paste/Drop deletes a marker created inside the currently open
        // native history gesture: erase the matching OP_CREATE_MARKER via OpExtra::cancel_create
        // instead of pushing a second OP_DELETE_MARKER undo entry that resurrects it on Ctrl+Z.
        OpExtra del_ex;
        const bool cancelling_open_create = is_native_history_open() && g_leader_open_creates.erase(uid) > 0;
        if (cancelling_open_create)
            del_ex.cancel_create = true;
        if (host_commit_and_broadcast(my_id(), 0, op, false, nullptr, nullptr, nullptr,
                                      cancelling_open_create ? &del_ex : nullptr)) {
            unbind_uid(uid);
            if (cancelling_open_create) {
                if (g_leader_open_creates.empty()) {
                    g_undo_router.on_cancel_history();
                    g_undo_router.mark_cancel_only();
                }
            } else {
                g_undo_router.mark_synced_gesture();
            }
            callguard::Hold applying(g_applying);
            o_DeleteMarker(data, marker);
        }
    } else if (is_ed_follower()) {
        if (guest_send_op_req(op) != 0)
            g_undo_router.mark_synced_gesture();
    }
}

static void SK_THISCALL h_SyncMarkerTransform(void* data, void* marker, bool snap)
{
    if (game::on_main() && g_in_create_depth == 0 && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 1u; // move/scale
        NativeMarkerInfo m{};
        if (read_marker_info(data, marker, m)) {
            ev.scale = m.scale;
            ev.asset_key = {m.class_key.v[0], m.class_key.v[1], m.class_key.v[2]};
        } else {
            ev.scale = 1.f;
        }
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev) == SC_HOOK_BLOCK)
            return;
    }
    if (!hooks_active() || g_in_create_depth > 0) {
        o_SyncMarkerTransform(data, marker, snap);
        return;
    }
    NativeMarkerInfo info;
    if (!read_marker_info(data, marker, info)) {
        o_SyncMarkerTransform(data, marker, snap);
        return;
    }
    auto it = g_slot_to_uid.find(info.slot_idx);
    if (it == g_slot_to_uid.end()) {
        o_SyncMarkerTransform(data, marker, snap);
        // Track cursor moves on staged (SGA-17) or in-flight Follower creates (e.g. Ctrl+C / Ctrl+V Paste)
        // so CommitHistory / K_OP_APPLIED sends the final cursor transform without double-undo.
        if (is_ed_follower()) {
            NativeMarkerInfo post_info;
            if (read_marker_info(data, marker, post_info)) {
                auto sit = g_follower_staged_creates.find(info.slot_idx);
                if (sit != g_follower_staged_creates.end()) {
                    for (int i = 0; i < 3; i++)
                        sit->second.op.pos[i] = post_info.pos[i];
                    for (int i = 0; i < 4; i++)
                        sit->second.op.rot[i] = post_info.rot[i];
                    sit->second.op.scale = post_info.scale;
                    sit->second.extra.has_elevation = true;
                    sit->second.extra.elevation = post_info.elevation;
                } else {
                    if (g_pending_local_creates.find_by_slot(info.slot_idx) && is_native_history_open())
                        g_undo_router.mark_synced_gesture();
                    g_pending_local_creates.update_transform(info.slot_idx, post_info.pos, post_info.rot,
                                                             post_info.scale, post_info.elevation);
                }
            }
        }
        return;
    }
    uint32_t uid = it->second;
    const DraftState& st = is_ed_leader() ? g_host.state : g_guest.state;
    const LeaseTable& lt = is_ed_leader() ? g_host.leases : g_guest.leases;

    if (!lt.can_edit(my_id(), uid, g_now)) {
        // BUG-1816 (GD-50): Editor Leader dragging a Guest-leased marker preempts the Guest's lease cleanly.
        if (is_ed_leader())
            request_lease_local(uid, wire::adv_editor::LEASE_ACQUIRE, true);
        if (!lt.can_edit(my_id(), uid, g_now)) {
            if (is_native_history_open())
                g_undo_router.mark_cancel_only();
            if (auto mit = st.markers.find(uid); mit != st.markers.end()) {
                callguard::Hold applying(g_applying);
                auto eit = st.marker_elevations.find(uid);
                write_marker_transform_native(data, marker, mit->second.pos, mit->second.rot, mit->second.scale, true,
                                              eit != st.marker_elevations.end() ? eit->second : 0.f,
                                              eit != st.marker_elevations.end());
            }
            throttled_feed("Adventure Editor: marker is locked by " + player_label(lt.holder_of(uid, g_now)));
            return;
        }
    }

    o_SyncMarkerTransform(data, marker, snap);

    // BUG-1790 (GAW-12): Re-read marker transform AFTER o_SyncMarkerTransform so terrain-snapped
    // coordinates (not pre-snap coords) are stored in g_dirty_xforms and sent in K_DRAG_PREVIEW.
    NativeMarkerInfo post_info;
    if (read_marker_info(data, marker, post_info))
        info = post_info;

    if (auto mit = st.markers.find(uid); mit != st.markers.end()) {
        const auto& m = mit->second;
        float prev_elev = st.elevation_of(uid);
        bool same = std::fabs(m.pos[0] - info.pos[0]) < 1e-4f && std::fabs(m.pos[1] - info.pos[1]) < 1e-4f &&
                    std::fabs(m.pos[2] - info.pos[2]) < 1e-4f && std::fabs(m.rot[0] - info.rot[0]) < 1e-4f &&
                    std::fabs(m.rot[1] - info.rot[1]) < 1e-4f && std::fabs(m.rot[2] - info.rot[2]) < 1e-4f &&
                    std::fabs(m.rot[3] - info.rot[3]) < 1e-4f && std::fabs(m.scale - info.scale) < 1e-4f &&
                    std::fabs(prev_elev - info.elevation) < 1e-4f;
        if (same && !g_dirty_xforms.count(uid))
            return;
    }

    g_undo_router.mark_synced_gesture();

    auto& pt = g_dirty_xforms[uid];
    pt.uid = uid;
    for (int i = 0; i < 3; i++)
        pt.pos[i] = info.pos[i];
    for (int i = 0; i < 4; i++)
        pt.rot[i] = info.rot[i];
    pt.scale = info.scale;
    pt.elevation = info.elevation;
    pt.last_touch = g_now;
    g_drag_leases.on_drag_touch(uid, g_now);

    if (g_now - pt.last_lease_renew >= kLeaseRenewPeriodSec) {
        pt.last_lease_renew = g_now;
        request_lease_local(uid, wire::adv_editor::LEASE_ACQUIRE);
        g_drag_leases.on_drag_acquire(uid, g_now);
    }
    if (g_now - pt.last_preview_sent >= kDragPreviewPeriodSec) {
        pt.last_preview_sent = g_now;
        wire::adv_editor::DragPreview dp;
        dp.hdr = {st.draft_key, st.session_id};
        dp.actor_id = my_id();
        dp.uid = uid;
        for (int i = 0; i < 3; i++)
            dp.pos[i] = info.pos[i];
        for (int i = 0; i < 4; i++)
            dp.rot[i] = info.rot[i];
        dp.scale = info.scale;
        DragPreviewWithElev wire_dp{dp, info.elevation};
        if (is_ed_leader())
            broadcast_editor(wire::adv_editor::K_DRAG_PREVIEW, wire_dp, false);
        else
            send_to_peer(ed_leader_peer(), wire::adv_editor::K_DRAG_PREVIEW, wire_dp, false);
        g_previews_tx++;
    }
}

static int SK_THISCALL h_AddAct(void* data, int insert_index)
{
    if (game::on_main() && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 5u; // act
        ev.scale = 1.f;
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev) == SC_HOOK_BLOCK)
            return -1;
    }
    if (!hooks_active())
        return o_AddAct(data, insert_index);

    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_ADD_ACT;
    op.act = (uint8_t)std::clamp(insert_index, 1, (int)wire::adv_editor::kMaxActs - 1);
    if (is_ed_leader()) {
        int res = o_AddAct(data, insert_index);
        if (res >= 0) {
            op.act = (uint8_t)res;
            if (host_commit_and_broadcast(my_id(), 0, op, false)) {
                remember_act_resource(data);
                g_undo_router.mark_synced_gesture();
            }
        }
        return res;
    }
    guest_send_op_req(op);
    if (is_native_history_open())
        g_undo_router.mark_cancel_only();
    return -1;
}

static void SK_THISCALL h_DeleteAct(void* data, int act_index)
{
    if (!hooks_active()) {
        o_DeleteAct(data, act_index);
        return;
    }
    if (!is_ed_leader()) {
        // BUG-1816 (GD-50) + #278 #32: Restrict destructive act deletion to the Editor Leader and cancel
        // Spore's open history entry so h_CommitHistory does not push bogus Undo or flash BLOB_RESOURCE.
        if (is_native_history_open())
            g_undo_router.mark_cancel_only();
        throttled_feed(i18n::tr("Adventure Editor: only the Editor Leader can delete acts"));
        return;
    }
    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_DELETE_ACT;
    op.act = (uint8_t)std::clamp(act_index, 0, (int)wire::adv_editor::kMaxActs - 1);
    std::vector<uint8_t> pre_blob;
    if (!serialize_authoritative_resource_for_broadcast(data, pre_blob)) {
        if (is_native_history_open())
            g_undo_router.mark_cancel_only();
        H->log(M, SK_WARN, "adv_editor: act deletion cancelled because the resource snapshot failed");
        return;
    }
    o_DeleteAct(data, act_index);
    if (host_commit_and_broadcast(my_id(), 0, op, false, nullptr, nullptr, &pre_blob)) {
        remember_act_resource(data);
        g_undo_router.mark_synced_gesture();
    }
}

static void SK_THISCALL h_SetCaptainAsset(void* data, const uint32_t* key)
{
    const uintptr_t caller = reinterpret_cast<uintptr_t>(__builtin_return_address(0));
    if (!hooks_active() || !key) {
        o_SetCaptainAsset(data, key);
        return;
    }
    const bool non_hist_caller =
        (a_SetCaptainRetInit != 0 && caller == a_SetCaptainRetInit) ||
        (a_SetCaptainRetMode != 0 && caller == a_SetCaptainRetMode);
    const bool hist_open = is_history_wrapped_captain_set(is_native_history_open(), non_hist_caller);
    if (!is_ed_leader()) {
        // BUG-1816 (GD-50) + #302 #19: Restrict adventure captain override to the Editor Leader.
        // Caller 0x00ED3ABF unconditionally writes res->mbLockCaptain (+0x14C) = 0 right after we return;
        // save its previous value and cancel the open history entry so res+0x14C = 0 never leaks into BLOB_RESOURCE.
        if (hist_open) {
            if (void* res = scenario_resource(data)) {
                g_restore_lock_captain_val = skg::field<uint8_t>(res, kResLockCaptainOff);
                g_restore_lock_captain_valid = true;
            }
            g_undo_router.mark_cancel_only();
        }
        if (a_SetCaptainRetMode == 0 || caller != a_SetCaptainRetMode) {
            throttled_feed(i18n::tr("Adventure Editor: only the Editor Leader can change the adventure captain"));
        }
        return;
    }
    const bool lock_captain_set =
        hist_open && [&]() {
            void* res = scenario_resource(data);
            return res != nullptr && skg::field<uint8_t>(res, kResLockCaptainOff) != 0u;
        }();
    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_SET_CAPTAIN;
    op.key.v[0] = key[0];
    op.key.v[1] = key[1];
    op.key.v[2] = key[2];
    o_SetCaptainAsset(data, key);
    // SGA-34: When Lock Captain (res+0x14C) is set on Leader during a history-wrapped SetCaptainAsset,
    // EP1 0x00ED3ABF clears res+0x14C = 0 right after we return. Leave UndoRouter as Native so CommitHistory
    // broadcasts BLOB_RESOURCE carrying both captain_key and mbLockCaptain = 0 (and native Undo restores both).
    if (should_route_captain_set_native(hist_open, lock_captain_set, g_editor_full_fix)) {
        g_host.state.captain_key = op.key;
        return;
    }
    if (!hist_open && op.key == g_host.state.captain_key)
        return;
    if (host_commit_and_broadcast(my_id(), 0, op, false)) {
        if (hist_open)
            g_undo_router.mark_synced_gesture();
        else
            g_undo_router.on_synced_op_committed_directly(g_last_remote_blob_rev);
    }
}

static void SK_THISCALL h_RemoveClass(void* data, int class_id)
{
    if (o_RemoveClass)
        o_RemoveClass(data, class_id);
    if (!game::on_main() || !hooks_active())
        return;
    // Prune markers belonging to the deleted cast class so Pass D in apply_scenario_resource_blob never
    // resurrects deleted classes/markers. Leave UndoRouter as Native so caller's CommitHistory broadcasts BLOB_RESOURCE.
    std::vector<uint32_t> removed =
        is_ed_leader() ? g_host.on_class_removed(class_id) : g_guest.state.prune_class(class_id);
    for (uint32_t uid : removed) {
        unbind_uid(uid);
        g_dirty_xforms.erase(uid);
        g_drag_leases.forget(uid);
    }
}

static void __cdecl h_CancelHistory()
{
    if (o_CancelHistory)
        o_CancelHistory();
    if (!game::on_main() || !hooks_active())
        return;
    g_leader_open_creates.clear();
    g_follower_staged_creates.clear();
    restore_lock_captain_if_pending(scenario_data());
    g_undo_router.on_cancel_history();
    flush_deferred_blobs();
}

static void SK_THISCALL h_StartHistory(void* data)
{
    if (hooks_active()) {
        g_leader_open_creates.clear();
        g_follower_staged_creates.clear();
        g_undo_router.on_native_start(g_last_remote_blob_rev);
    }
    if (o_StartHistory)
        o_StartHistory(data);
}

static void SK_THISCALL h_CommitHistory(void* data)
{
    if (!hooks_active()) {
        o_CommitHistory(data);
        return;
    }
    restore_lock_captain_if_pending(data);
    if (is_ed_follower() && !g_follower_staged_creates.empty())
        flush_follower_staged_creates();
    if (!g_dirty_xforms.empty())
        flush_dirty_transforms(true);
    g_leader_open_creates.clear();
    release_all_drag_leases();
    UndoRoute route = g_undo_router.on_commit_history(g_last_remote_blob_rev);
    CommitHistoryAction act = decide_commit_history_action(route);
    if (act.run_native_commit) {
        o_CommitHistory(data);
        // BUG-1671 / BUG-1816 (GD-49): Re-apply authoritative marker transforms on Leader before broadcasting BLOB_RESOURCE.
        if (g_editor_full_fix) {
            std::vector<uint8_t> blob;
            if (serialize_authoritative_resource_for_broadcast(data, blob))
                broadcast_resource_blob_from_native_edit(blob);
        }
    } else {
        // P0-21 + #278 #32: Invoke CancelHistoryEntry (EP1 0x00F3BF50) directly via trampoline to release pending
        // snapshot [0x016065FC] and restore enabled byte [0x016065F8] = 1 without pushing Undo or flashing BLOB_RESOURCE.
        if (act.cancel_pending_entry) {
            if (o_CancelHistory)
                o_CancelHistory();
            else if (a_CancelHistory)
                skg::cdecl_call<void>(a_CancelHistory);
        }
        if (act.bump_dirty_counter) {
            if (void* hist = (void*)a_EditHistorySingleton; hist && skg::readable(hist, 0x28))
                skg::field<uint32_t>(hist, 0x18) += 1u;
        }
    }
    flush_deferred_blobs();
}

// BUG-1671 / BUG-1739: Sync all planet/terraform edits (sculpt/paint, colors, themes, water/temp/atmo/sun sliders,
// flora, music/soundscape/sky FX/lighting) via PropertyList blob when TerraformMode commits history, and push a
// Native entry onto UndoRouter so Ctrl+Z undoes the terraform stroke instead of an older synced marker edit.
static void SK_THISCALL h_TerraformCommitHistory(void* tf)
{
    if (o_TerraformCommitHistory)
        o_TerraformCommitHistory(tf);
    if (!game::on_main() || !hooks_active() || !tf)
        return;
    g_undo_router.on_native_commit(g_last_remote_blob_rev);
    g_terraform_dirty = true;
    g_last_terraform_data = scenario_data();
    if (!g_editor_full_fix)
        return;
    std::vector<uint8_t> blob;
    if (serialize_terraform_props(tf, blob))
        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, blob);
}

// #302 #18: Planet Theme (0x00F378E0, also called by Default Theme 0x00F379C0) and Music (0x00F339F0) bypass
// TerraformCommitHistory; serialize and sync BLOB_TERRAFORM whenever they run locally.
static void SK_THISCALL h_TerraformSetPlanetTheme(void* tf, const uint32_t* key, uint8_t flag)
{
    if (o_TerraformSetPlanetTheme)
        o_TerraformSetPlanetTheme(tf, key, flag);
    if (!game::on_main() || !hooks_active() || !tf || !g_editor_full_fix)
        return;
    g_terraform_dirty = true;
    g_last_terraform_data = scenario_data();
    std::vector<uint8_t> blob;
    if (serialize_terraform_props(tf, blob))
        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, blob);
}

static void SK_THISCALL h_TerraformSetMusic(void* tf, const uint32_t* key)
{
    if (o_TerraformSetMusic)
        o_TerraformSetMusic(tf, key);
    if (!game::on_main() || !hooks_active() || !tf || !g_editor_full_fix)
        return;
    g_terraform_dirty = true;
    g_last_terraform_data = scenario_data();
    std::vector<uint8_t> blob;
    if (serialize_terraform_props(tf, blob))
        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, blob);
}

// #302 #18: ClearAdventure (0x00F44C70) bypasses CommitHistory and wipes resource, terrain, metadata, and history.
// Restrict destructive adventure wipe to the Editor Leader and broadcast full cleared state to Followers.
static void SK_THISCALL h_ClearAdventure(void* data)
{
    if (!game::on_main() || !hooks_active()) {
        if (o_ClearAdventure)
            o_ClearAdventure(data);
        return;
    }
    if (!is_ed_leader()) {
        throttled_feed(i18n::tr("Adventure Editor: only the Editor Leader can clear the adventure"));
        return;
    }
    {
        callguard::Hold applying(g_applying);
        if (o_ClearAdventure)
            o_ClearAdventure(data);
    }
    g_host.state.markers.clear();
    g_host.state.marker_elevations.clear();
    g_host.leases.clear();
    g_host.history.clear();
    g_host.state.num_acts = (uint8_t)native_num_acts(data);
    g_host.state.current_act = 0;
    g_host.state.captain_key = native_captain_key(data);
    g_uid_to_slot.clear();
    g_slot_to_uid.clear();
    g_leader_open_creates.clear();
    g_follower_staged_creates.clear();
    g_dirty_xforms.clear();
    g_drag_leases.clear();
    g_sel_leases.clear();
    g_undo_router.clear();
    g_host.bump_rev_snapshot_only();
    broadcast_snapshot_chunks();
    if (g_editor_full_fix) {
        std::vector<uint8_t> blob;
        if (serialize_scenario_resource(data, blob))
            send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob);
        if (scenario_loader_ready()) {
            if (void* sm = scenario_mode(); sm && skg::readable(sm, 0x20)) {
                if (void* tf = skg::field<void*>(sm, 0x18)) {
                    g_terraform_dirty = true;
                    g_last_terraform_data = data;
                    std::vector<uint8_t> tf_blob;
                    if (serialize_terraform_props(tf, tf_blob))
                        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_blob);
                }
            }
        }
        send_current_meta(data);
    }
}

// #302 P2 #5: Adventure Title / Description / Tags live on cScenarioData +0x4C/+0x5C/+0x6C (outside cScenarioResource).
static void SK_THISCALL h_SetName(void* iface_plus4, const uint16_t* text)
{
    void* data = iface_plus4 ? ((uint8_t*)iface_plus4 - 0x04) : nullptr;
    std::vector<uint16_t> before;
    bool track = game::on_main() && hooks_active() && g_editor_full_fix && data;
    if (track)
        read_eastl_string16(data, kDataMetaNameOff, before, adv_editor_ext::AdventureMeta::kMaxNameUnits);
    if (o_SetName)
        o_SetName(iface_plus4, text);
    if (track) {
        std::vector<uint16_t> after;
        read_eastl_string16(data, kDataMetaNameOff, after, adv_editor_ext::AdventureMeta::kMaxNameUnits);
        if (after != before)
            send_current_meta(data);
    }
}

static void SK_THISCALL h_SetDesc(void* iface_plus4, const uint16_t* text)
{
    if (game::on_main() && modsdk_hooks::has_hooks(SC_HOOK_ADV_EDITOR_OP)) {
        uint32_t tbytes = 0u;
        if (text) {
            const uint32_t max_u = std::max<uint32_t>(
                static_cast<uint32_t>(adv_editor_ext::AdventureMeta::kMaxDescUnits),
                modsdk_hooks::limit_effective(SC_LIMIT_GA_TEXT_BYTES));
            while (tbytes < max_u && skg::readable(text + tbytes, 2) && text[tbytes] != 0u)
                tbytes++;
            tbytes *= 2u;
        }
        ScEvAdvEditorOp ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.peer_id = static_cast<uint32_t>(my_id());
        ev.op_kind = 4u; // text
        ev.text_bytes = tbytes;
        ev.is_host = is_host() ? 1u : 0u;
        if (modsdk_hooks::dispatch(SC_HOOK_ADV_EDITOR_OP, &ev) == SC_HOOK_BLOCK)
            return;
    }
    void* data = iface_plus4 ? ((uint8_t*)iface_plus4 - 0x04) : nullptr;
    const size_t max_desc_units = std::max<size_t>(
        adv_editor_ext::AdventureMeta::kMaxDescUnits,
        static_cast<size_t>(modsdk_hooks::limit_effective(SC_LIMIT_GA_TEXT_BYTES)));
    std::vector<uint16_t> before;
    bool track = game::on_main() && hooks_active() && g_editor_full_fix && data;
    if (track)
        read_eastl_string16(data, kDataMetaDescOff, before, max_desc_units);
    if (o_SetDesc)
        o_SetDesc(iface_plus4, text);
    if (track) {
        std::vector<uint16_t> after;
        read_eastl_string16(data, kDataMetaDescOff, after, max_desc_units);
        if (after != before)
            send_current_meta(data);
    }
}

static void SK_THISCALL h_SetTags(void* iface_plus4, const uint16_t* text)
{
    void* data = iface_plus4 ? ((uint8_t*)iface_plus4 - 0x04) : nullptr;
    std::vector<uint16_t> before;
    bool track = game::on_main() && hooks_active() && g_editor_full_fix && data;
    if (track)
        read_eastl_string16(data, kDataMetaTagsOff, before, adv_editor_ext::AdventureMeta::kMaxTagsUnits);
    if (o_SetTags)
        o_SetTags(iface_plus4, text);
    if (track) {
        std::vector<uint16_t> after;
        read_eastl_string16(data, kDataMetaTagsOff, after, adv_editor_ext::AdventureMeta::kMaxTagsUnits);
        if (after != before)
            send_current_meta(data);
    }
}

// BUG-1671 / BUG-1790 (GAW-07) / BUG-1816 (GD-64): Only the Editor Leader transitions the group into Test Play;
// Guests clicking Test Play notify the Leader instead of yanking teammates out of active edits and wiping Undo.
static void SK_THISCALL h_SwitchToPlayMode(void* sm, uint32_t arg1)
{
    if (game::on_main() && hooks_active() && g_editor_full_fix) {
        TestPlayAction act = decide_test_play_local(is_ed_leader());
        if (act == TestPlayAction::GuestNotifyLeader) {
            wire::adv_editor::DraftHeader hdr{g_guest.state.draft_key, g_guest.state.session_id};
            adv_editor_ext::TestPlayMsg tp{hdr.draft_key, hdr.session_id, 1u};
            send_to_peer_u8(ed_leader_peer(), adv_editor_ext::K_ED_TEST_PLAY, tp, true);
            throttled_feed(i18n::tr("Adventure Editor: requested Test Play from the Editor Leader"));
            return;
        }
        if (act == TestPlayAction::LeaderBroadcastAndEnter) {
            if (!g_dirty_xforms.empty())
                flush_dirty_transforms(true);
            for (uint32_t uid : g_drag_leases.take_all())
                request_lease_local(uid, wire::adv_editor::LEASE_RELEASE);
            if (void* data = scenario_data()) {
                // Flush pending and deferred remote blobs synchronously on Leader before broadcasting
                // final state and entering Test Play so deferred blobs are never lost (matches EnterTestPlay).
                uint32_t cur_sid = g_host.active() ? g_host.state.session_id : 0u;
                std::vector<NativeJob> pending_blobs;
                for (auto it = g_native_jobs.begin(); it != g_native_jobs.end();) {
                    if (it->kind == NativeJobKind::ApplyTerraformBlob ||
                        it->kind == NativeJobKind::ApplyResourceBlob) {
                        if (cur_sid != 0 && it->session_id == cur_sid)
                            pending_blobs.push_back(std::move(*it));
                        it = g_native_jobs.erase(it);
                    } else {
                        ++it;
                    }
                }
                {
                    callguard::Hold applying(g_applying);
                    for (auto& pj : pending_blobs) {
                        if (pj.kind == NativeJobKind::ApplyTerraformBlob)
                            apply_terraform_props_blob(pj.blob, pj.actor_id);
                        else
                            apply_scenario_resource_blob(data, pj.blob, pj.actor_id, false, pj.preserve_markers,
                                                         pj.has_base_rev, pj.base_rev);
                    }
                    if (!g_deferred_blobs.empty()) {
                        auto ready = g_deferred_blobs.take_ready(false);
                        for (auto& b : ready) {
                            if (cur_sid == 0 || b.session_id != cur_sid)
                                continue;
                            if (b.blob_kind == adv_editor_ext::BLOB_TERRAFORM)
                                apply_terraform_props_blob(b.bytes, b.actor_id);
                            else
                                apply_scenario_resource_blob(data, b.bytes, b.actor_id, false, true, b.has_base_rev,
                                                             b.base_rev);
                        }
                    }
                }
                std::vector<uint8_t> blob;
                if (serialize_authoritative_resource_for_broadcast(data, blob))
                    send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob);
                send_current_meta(data);
                if (g_terraform_dirty && scenario_loader_ready()) {
                    if (void* sm_tf = scenario_mode(); sm_tf && skg::readable(sm_tf, 0x20)) {
                        if (void* tf = skg::field<void*>(sm_tf, 0x18)) {
                            std::vector<uint8_t> tf_blob;
                            if (serialize_terraform_props(tf, tf_blob))
                                send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_blob);
                        }
                    }
                }
            }
            drain_outgoing_blobs(true);
            g_test_play_ctx.reset();
            g_test_play_ctx.active = true;
            g_test_play_ctx.was_leader = true;
            g_test_play_ctx.leader_id = my_id();
            g_test_play_ctx.draft_key = g_host.state.draft_key;
            g_test_play_ctx.session_id = g_host.state.session_id;
            adv_editor_ext::TestPlayMsg tp{g_host.state.draft_key, g_host.state.session_id, 1u};
            broadcast_editor_u8(adv_editor_ext::K_ED_TEST_PLAY, tp, true);
            g_test_plays++;
        }
    }
    if (o_SwitchToPlayMode)
        o_SwitchToPlayMode(sm, arg1);
}

// #302 #21: Hook ScenarioMode_SwitchToEditMode (EP1 0x00EF1280) so when the Editor Leader exits Test Play
// back to Edit Mode, Followers in Test Play are brought back to Edit Mode cleanly.
static void SK_THISCALL h_SwitchToEditMode(void* sm)
{
    if (game::on_main() && !g_applying && g_shared_editor_fix && g_editor_full_fix && connected() &&
        game::mode_id() == modes::kScenario && modes::adventure_sub_mode() == 2 && g_test_play_ctx.active &&
        g_test_play_ctx.was_leader) {
        adv_editor_ext::TestPlayMsg tp{g_test_play_ctx.draft_key, g_test_play_ctx.session_id, 0u};
        g_test_play_ctx.active = false;
        if (is_host() && C.sess) {
            for (const auto& p : C.sess->players()) {
                if (p.id != 0 && peer_reads_editor(p.id))
                    send_direct_u8(p.id, adv_editor_ext::K_ED_TEST_PLAY, tp, true);
            }
        } else if (is_guest() && host_reads_editor()) {
            send_direct_u8(0, adv_editor_ext::K_ED_TEST_PLAY, tp, true);
        }
    }
    if (o_SwitchToEditMode)
        o_SwitchToEditMode(sm);
}

static void exit_test_play_task(void*)
{
    g_exit_test_play_queued = false;
    if (!g_shared_editor_fix || !g_editor_full_fix || !connected())
        return;
    if (game::mode_id() != modes::kScenario || modes::adventure_sub_mode() != 2 || !o_SwitchToEditMode)
        return;
    void* sm = scenario_mode();
    if (!sm || !skg::readable(sm, 0xD4) || !skg::field<void*>(sm, 0x10) || !skg::field<void*>(sm, 0x14))
        return;
    callguard::Hold applying(g_applying);
    o_SwitchToEditMode(sm);
}

static bool SK_THISCALL h_CanUndo(void* hist)
{
    if (!hooks_active())
        return o_CanUndo(hist);
    uint8_t ud = is_ed_leader() ? g_host.undo_depth(my_id()) : g_guest.my_undo_depth;
    uint8_t pend = 0;
    if (is_ed_follower()) {
        for (const auto& [_, is_u] : g_pending_undo_ops)
            if (is_u && pend < 255)
                pend++;
    }
    bool native_ok = o_CanUndo ? o_CanUndo(hist) : false;
    return can_undo_follower(ud, pend, native_ok, g_undo_router);
}

static bool SK_THISCALL h_CanRedo(void* hist)
{
    if (!hooks_active())
        return o_CanRedo(hist);
    uint8_t rd = is_ed_leader() ? g_host.redo_depth(my_id()) : g_guest.my_redo_depth;
    uint8_t pend = 0;
    if (is_ed_follower()) {
        for (const auto& [_, is_u] : g_pending_undo_ops)
            if (!is_u && pend < 255)
                pend++;
    }
    bool native_ok = o_CanRedo ? o_CanRedo(hist) : false;
    return can_redo_follower(rd, pend, native_ok, g_undo_router);
}

static void SK_THISCALL h_Undo(void* hist)
{
    if (!hooks_active()) {
        o_Undo(hist);
        return;
    }
    bool flushed = flush_dirty_transforms(true);
    uint8_t ud = is_ed_leader() ? g_host.undo_depth(my_id()) : g_guest.my_undo_depth;
    if (flushed && ud == 0)
        ud = 1;
    bool native_ok = o_CanUndo ? o_CanUndo(hist) : false;
    UndoRoute route = g_undo_router.peek_undo(ud, native_ok);
    if (route == UndoRoute::None)
        return;
    if (route == UndoRoute::Native) {
        // BUG-1816 (GD-50): Refuse stale native Ctrl+Z that would silently overwrite newer teammate commits.
        if (g_undo_router.is_native_undo_blocked()) {
            g_undo_router.discard_blocked_native_undo();
            notify_undo_blocked();
            return;
        }
        g_undo_router.consume_undo(UndoRoute::Native);
        void* sm = scenario_mode();
        void* tf = (g_editor_full_fix && sm && skg::readable(sm, 0x20)) ? skg::field<void*>(sm, 0x18) : nullptr;
        uint32_t res_crc_before = 0;
        size_t res_size_before = 0;
        bool had_res_before = false;
        if (g_editor_full_fix) {
            if (void* data_before = scenario_data()) {
                std::vector<uint8_t> res_before;
                if (serialize_scenario_resource(data_before, res_before)) {
                    res_crc_before = adv_editor_ext::crc32_bytes(res_before.data(), res_before.size());
                    res_size_before = res_before.size();
                    had_res_before = true;
                }
            }
        }
        uint32_t tf_crc_before = 0;
        bool had_tf_before = false;
        if (tf) {
            std::vector<uint8_t> tf_before;
            if (serialize_terraform_props(tf, tf_before)) {
                tf_crc_before = adv_editor_ext::crc32_bytes(tf_before.data(), tf_before.size());
                had_tf_before = true;
            }
        }
        void* data = nullptr;
        {
            callguard::Hold applying(g_applying);
            o_Undo(hist);
            data = scenario_data();
            // SGA-23: Re-snapshot DraftState from native markers instead of reconcile_snapshot_native_now
            // so Pass C never deletes restored RemoveClass markers and K_SNAPSHOT stays aligned with BLOB_RESOURCE.
            if (data)
                rebind_markers_after_reload(data);
        }
        if (g_editor_full_fix && data) {
            // BUG-1790 (GAW-12): Only send BLOB_RESOURCE when scenario resource bytes actually changed
            // (so pure Terraform undo does not trigger a needless full scene reload on peers).
            std::vector<uint8_t> blob;
            if (serialize_authoritative_resource_for_broadcast(data, blob)) {
                uint32_t res_crc_after = adv_editor_ext::crc32_bytes(blob.data(), blob.size());
                if (!had_res_before || blob.size() != res_size_before || res_crc_after != res_crc_before)
                    broadcast_resource_blob_from_native_edit(blob, {blob.size(), res_crc_after});
            }
            if (tf) {
                std::vector<uint8_t> tf_after;
                if (serialize_terraform_props(tf, tf_after)) {
                    uint32_t tf_crc_after = adv_editor_ext::crc32_bytes(tf_after.data(), tf_after.size());
                    if (!had_tf_before || tf_crc_after != tf_crc_before) {
                        g_terraform_dirty = true;
                        g_last_terraform_data = data;
                        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_after);
                    }
                }
            }
        } else if (data && is_ed_leader() && g_host.active() && connected()) {
            g_host.bump_rev_snapshot_only();
            broadcast_snapshot_chunks();
        }
        return;
    }
    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_UNDO;
    if (is_ed_leader()) {
        if (g_host.undo_restores_resource()) {
            queue_deleted_act_restore();
            return;
        }
        if (host_commit_and_broadcast(my_id(), 0, op, true))
            g_undo_router.consume_undo(UndoRoute::Synced);
    } else {
        // Wait for any in-flight Follower Undo/Redo RPC to settle before sending another,
        // and consume only on Leader K_OP_APPLIED confirmation so rejections never corrupt UndoRouter.
        if (!g_pending_undo_ops.empty())
            return;
        uint32_t cid = guest_send_op_req(op);
        if (cid != 0)
            g_pending_undo_ops[cid] = true;
    }
}

static void SK_THISCALL h_Redo(void* hist)
{
    if (!hooks_active()) {
        o_Redo(hist);
        return;
    }
    flush_dirty_transforms(true);
    uint8_t rd = is_ed_leader() ? g_host.redo_depth(my_id()) : g_guest.my_redo_depth;
    bool native_ok = o_CanRedo ? o_CanRedo(hist) : false;
    UndoRoute route = g_undo_router.peek_redo(rd, native_ok);
    if (route == UndoRoute::None)
        return;
    if (route == UndoRoute::Native) {
        // BUG-1816 (GD-50): Refuse stale native Ctrl+Y that would silently overwrite newer teammate commits.
        if (g_undo_router.is_native_redo_blocked()) {
            g_undo_router.discard_blocked_native_redo();
            throttled_feed(i18n::tr("Redo blocked: a teammate committed newer changes"));
            return;
        }
        g_undo_router.consume_redo(UndoRoute::Native);
        void* sm = scenario_mode();
        void* tf = (g_editor_full_fix && sm && skg::readable(sm, 0x20)) ? skg::field<void*>(sm, 0x18) : nullptr;
        uint32_t res_crc_before = 0;
        size_t res_size_before = 0;
        bool had_res_before = false;
        if (g_editor_full_fix) {
            if (void* data_before = scenario_data()) {
                std::vector<uint8_t> res_before;
                if (serialize_scenario_resource(data_before, res_before)) {
                    res_crc_before = adv_editor_ext::crc32_bytes(res_before.data(), res_before.size());
                    res_size_before = res_before.size();
                    had_res_before = true;
                }
            }
        }
        uint32_t tf_crc_before = 0;
        bool had_tf_before = false;
        if (tf) {
            std::vector<uint8_t> tf_before;
            if (serialize_terraform_props(tf, tf_before)) {
                tf_crc_before = adv_editor_ext::crc32_bytes(tf_before.data(), tf_before.size());
                had_tf_before = true;
            }
        }
        void* data = nullptr;
        {
            callguard::Hold applying(g_applying);
            o_Redo(hist);
            data = scenario_data();
            // SGA-23: Re-snapshot DraftState from native markers instead of reconcile_snapshot_native_now
            // so Pass C never deletes restored RemoveClass markers and K_SNAPSHOT stays aligned with BLOB_RESOURCE.
            if (data)
                rebind_markers_after_reload(data);
        }
        if (g_editor_full_fix && data) {
            // BUG-1790 (GAW-12): Only send BLOB_RESOURCE when scenario resource bytes actually changed.
            std::vector<uint8_t> blob;
            if (serialize_authoritative_resource_for_broadcast(data, blob)) {
                uint32_t res_crc_after = adv_editor_ext::crc32_bytes(blob.data(), blob.size());
                if (!had_res_before || blob.size() != res_size_before || res_crc_after != res_crc_before)
                    broadcast_resource_blob_from_native_edit(blob, {blob.size(), res_crc_after});
            }
            if (tf) {
                std::vector<uint8_t> tf_after;
                if (serialize_terraform_props(tf, tf_after)) {
                    uint32_t tf_crc_after = adv_editor_ext::crc32_bytes(tf_after.data(), tf_after.size());
                    if (!had_tf_before || tf_crc_after != tf_crc_before) {
                        g_terraform_dirty = true;
                        g_last_terraform_data = data;
                        send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_after);
                    }
                }
            }
        } else if (data && is_ed_leader() && g_host.active() && connected()) {
            g_host.bump_rev_snapshot_only();
            broadcast_snapshot_chunks();
        }
        return;
    }
    wire::adv_editor::OpData op;
    op.kind = wire::adv_editor::OP_REDO;
    if (is_ed_leader()) {
        if (host_commit_and_broadcast(my_id(), 0, op, true))
            g_undo_router.consume_redo(UndoRoute::Synced);
    } else {
        if (!g_pending_undo_ops.empty())
            return;
        uint32_t cid = guest_send_op_req(op);
        if (cid != 0)
            g_pending_undo_ops[cid] = false;
    }
}

static void SK_THISCALL h_Save(void* data, bool save_as)
{
    o_Save(data, save_as);
    if (g_shared_editor_fix && connected() && in_edit_mode()) {
        if (is_ed_leader()) {
            host_ensure_session(data);
        } else if (is_ed_follower() && g_guest.synced) {
            wire::Key3 dk = current_draft_key();
            g_guest.adopt_draft_key_if_needed(g_guest.state.draft_key, dk);
            g_last_local_dk = dk;
        }
        if (hooks_active()) {
            uint32_t rev = is_ed_leader() ? g_host.state.rev : g_guest.state.rev;
            H->log(M, SK_INFO, "adv_editor: local save triggered (save_as=%d rev=%u leader=%d)", (int)save_as, rev,
                   (int)is_ed_leader());
            if (C.feed) {
                if (is_ed_leader()) {
                    C.feed(std::string(i18n::tr("Adventure Editor: saved draft at rev ")) +
                           std::to_string(rev));
                } else {
                    // BUG-1816 (GD-64): Clarify that a Guest save only writes a local backup copy.
                    C.feed(std::string(i18n::tr("Adventure Editor: saved local backup at rev ")) +
                           std::to_string(rev) +
                           i18n::tr(" (only the Host saves the canonical adventure)"));
                }
            }
        }
    }
}

// ---------------- Network Message Dispatch ----------------
static void dispatch_editor_message(uint8_t from, uint8_t kind, net::Reader& r)
{
    using namespace wire::adv_editor;
    if (!g_shared_editor_fix || !connected() || !in_edit_mode())
        return;
    void* data = scenario_data();
    if (!data)
        return;
    wire::Key3 dk = current_draft_key();
    const uint8_t me = my_id();
    const uint8_t ldr = ed_leader_peer();

    switch (kind) {
    case K_HELLO_SYNC: {
        HelloSync msg;
        if (!msg.read(r))
            return;
        if (is_ed_follower() && from == ldr) {
            guest_handle_session_reset(msg.hdr, dk);
            return;
        }
        if (!is_ed_leader() || from == me)
            return;
        if (msg.hdr.draft_key != dk && !GuestEditor::is_empty_key(msg.hdr.draft_key))
            return;
        // Defer session setup and snapshot/blob serialization outside D3D9 Present (BUG-26).
        for (auto& j : g_native_jobs) {
            if (j.kind == NativeJobKind::HandleHelloSync && j.actor_id == from) {
                j.hello = msg;
                return;
            }
        }
        NativeJob job;
        job.kind = NativeJobKind::HandleHelloSync;
        job.actor_id = from;
        job.hello = msg;
        queue_native_job(std::move(job));
        break;
    }
    case K_SNAPSHOT: {
        SnapshotChunk chunk;
        if (!is_ed_follower() || from != ldr || !chunk.read(r))
            return;
        std::vector<float> elevs;
        read_snapshot_elevations_tail(r, chunk.markers.size(), elevs);
        if (!g_guest.accepts_draft_key(chunk.hdr.draft_key, dk))
            return;
        g_guest.my_id = me;
        uint32_t prev_sid = g_guest.state.session_id;
        if (g_guest.on_snapshot_chunk(chunk, elevs.empty() ? nullptr : &elevs)) {
            if (prev_sid != 0 && prev_sid != g_guest.state.session_id)
                clear_local_editor_bindings(false, false, true);
            g_pending_undo_ops.clear();
            note_remote_editor_commit();
            g_guest.adopt_draft_key_if_needed(chunk.hdr.draft_key, dk);
            g_snaps_rx++;
            H->log(M, SK_INFO, "adv_editor: follower received full snapshot from leader(%u) (session=%08X rev=%u markers=%zu acts=%u)",
                   from, g_guest.state.session_id, g_guest.state.rev, g_guest.state.markers.size(), g_guest.state.num_acts);
            NativeJob job;
            job.kind = NativeJobKind::ReconcileSnapshot;
            queue_native_job(std::move(job));
        }
        break;
    }
    case K_OP_REQ: {
        OpReq req;
        if (!is_ed_leader() || from == me || !req.read(r) || !g_host.active())
            return;
        OpExtra extra;
        read_op_extra_tail(r, extra);
        if (req.hdr.draft_key != g_host.state.draft_key || req.hdr.session_id != g_host.state.session_id) {
            send_session_reset_to_peer(from, g_host.state.draft_key, g_host.state.session_id);
            return;
        }
        g_ops_rx++;
        host_commit_and_broadcast(from, req.client_op_id, req.op, true, nullptr, nullptr, nullptr, &extra);
        break;
    }
    case K_OP_APPLIED: {
        OpApplied applied;
        if (!is_ed_follower() || from != ldr || !applied.read(r) || !g_guest.synced)
            return;
        OpExtra extra;
        read_op_extra_tail(r, extra);
        if (g_guest.session_mismatch(applied.hdr)) {
            guest_handle_session_reset(applied.hdr, dk);
            return;
        }
        g_ops_rx++;
        std::vector<OpApplied> ready;
        std::vector<OpExtra> ready_extras;
        g_guest.on_op_applied(applied, ready, &extra, &ready_extras);
        for (size_t i = 0; i < ready.size(); i++) {
            auto& a = ready[i];
            if (a.actor_id == me && a.client_op_id != 0) {
                auto uit = g_pending_undo_ops.find(a.client_op_id);
                if (uit != g_pending_undo_ops.end()) {
                    if (uit->second)
                        g_undo_router.consume_undo(UndoRoute::Synced);
                    else
                        g_undo_router.consume_redo(UndoRoute::Synced);
                    g_pending_undo_ops.erase(uit);
                }
            }
            // An older native snapshot must not remove even our own leader-approved act.
            if (a.actor_id != me || a.op.kind == OP_ADD_ACT) {
                note_remote_editor_commit();
            }
            NativeJob job;
            job.kind = NativeJobKind::ApplyOp;
            job.applied = std::move(a);
            if (i < ready_extras.size())
                job.op_extra = ready_extras[i];
            queue_native_job(std::move(job));
        }
        break;
    }
    case K_LEASE: {
        LeaseMsg lm;
        if (!lm.read(r))
            return;
        if (is_ed_leader() && from != me && g_host.active()) {
            if (lm.hdr.session_id != g_host.state.session_id || lm.hdr.draft_key != g_host.state.draft_key) {
                send_session_reset_to_peer(from, g_host.state.draft_key, g_host.state.session_id);
                return;
            }
            if (lm.action == LEASE_ACQUIRE || lm.action == LEASE_RENEW) {
                uint8_t holder = kNoOwner;
                double ttl = lm.ttl_ms > 0 ? (double)lm.ttl_ms / 1000.0 : kLeaseTtlSec;
                if (g_host.leases.acquire_or_renew(lm.uid, from, g_now, ttl, &holder)) {
                    LeaseMsg resp{lm.hdr, LEASE_GRANT, lm.uid, from, (uint32_t)(std::min(ttl, kLeaseTtlSec) * 1000.0)};
                    broadcast_editor(K_LEASE, resp, true);
                } else {
                    uint32_t rem_ms = g_host.leases.remaining_ttl_ms(lm.uid, g_now);
                    LeaseMsg resp{lm.hdr, LEASE_DENY, lm.uid, holder, rem_ms};
                    send_to_peer(from, K_LEASE, resp, true);
                }
            } else if (lm.action == LEASE_RELEASE) {
                if (g_host.leases.release(lm.uid, from)) {
                    LeaseMsg resp{lm.hdr, LEASE_RELEASE, lm.uid, from, 0};
                    broadcast_editor(K_LEASE, resp, true);
                }
            }
        } else if (is_ed_follower() && from == ldr && g_guest.synced) {
            if (g_guest.session_mismatch(lm.hdr)) {
                guest_handle_session_reset(lm.hdr, dk);
                return;
            }
            g_guest.on_lease(lm, g_now);
            if (lm.action == LEASE_DENY) {
                g_dirty_xforms.erase(lm.uid);
                g_drag_leases.forget(lm.uid);
                if (const MarkerRec* m = g_guest.find_marker(lm.uid)) {
                    auto eit = g_guest.state.marker_elevations.find(lm.uid);
                    queue_snap_back_marker(*m, eit != g_guest.state.marker_elevations.end() ? eit->second : 0.f,
                                           eit != g_guest.state.marker_elevations.end());
                }
                if (lm.owner_id == kNoOwner) {
                    throttled_feed(i18n::tr("Adventure Editor: lease limit reached (max 16 markers)"));
                } else {
                    throttled_feed("Adventure Editor: marker locked by " + player_label(lm.owner_id));
                }
            } else if (lm.action == LEASE_EXPIRED && lm.owner_id == me) {
                g_drag_leases.forget(lm.uid);
            }
        }
        break;
    }
    case K_DRAG_PREVIEW: {
        DragPreview dp;
        if (!dp.read(r))
            return;
        float elev = 0.f;
        bool has_elev = false;
        read_preview_elevation_tail(r, elev, has_elev);
        if (is_ed_leader() && from != me && g_host.active() && dp.hdr.session_id == g_host.state.session_id) {
            if (!g_host.leases.can_edit(from, dp.uid, g_now))
                return;
            dp.actor_id = from;
            g_previews_rx++;
            if (has_elev) {
                DragPreviewWithElev wire_dp{dp, elev};
                broadcast_editor(K_DRAG_PREVIEW, wire_dp, false, from);
            } else {
                broadcast_editor(K_DRAG_PREVIEW, dp, false, from);
            }
            NativeJob job;
            job.kind = NativeJobKind::ApplyPreview;
            job.preview = dp;
            job.preview_elevation = elev;
            job.has_preview_elevation = has_elev;
            queue_native_job(std::move(job));
        } else if (is_ed_follower() && from == ldr && g_guest.synced && dp.hdr.session_id == g_guest.state.session_id) {
            if (dp.actor_id == me || g_guest.leases.holder_of(dp.uid, g_now) == me)
                return;
            g_previews_rx++;
            NativeJob job;
            job.kind = NativeJobKind::ApplyPreview;
            job.preview = dp;
            job.preview_elevation = elev;
            job.has_preview_elevation = has_elev;
            queue_native_job(std::move(job));
        }
        break;
    }
    case K_OP_REJECT: {
        OpReject rej;
        if (!is_ed_follower() || from != ldr || !rej.read(r) || !g_guest.synced)
            return;
        if (g_guest.session_mismatch(rej.hdr)) {
            guest_handle_session_reset(rej.hdr, dk);
            return;
        }
        g_rejects_rx++;
        if (rej.client_op_id != 0) {
            PendingLocalCreate plc;
            if (g_pending_local_creates.take(rej.client_op_id, plc) && !plc.cancelled) {
                NativeJob job;
                job.kind = NativeJobKind::DeleteSlot;
                job.slot_idx = plc.slot_idx;
                queue_native_job(std::move(job));
            }
            auto uit = g_pending_undo_ops.find(rej.client_op_id);
            if (uit != g_pending_undo_ops.end())
                g_pending_undo_ops.erase(uit);
        }
        if (rej.uid != 0) {
            g_dirty_xforms.erase(rej.uid);
            g_drag_leases.forget(rej.uid);
        }
        MarkerRec snap;
        if (g_guest.on_op_reject(rej, g_now, &snap)) {
            auto eit = g_guest.state.marker_elevations.find(snap.uid);
            queue_snap_back_marker(snap, eit != g_guest.state.marker_elevations.end() ? eit->second : 0.f,
                                   eit != g_guest.state.marker_elevations.end());
        }
        std::string msg = std::string("Adventure Editor: ") + reject_name(rej.reason);
        if (rej.reason == REJECT_LEASE_HELD && rej.holder_id != kNoOwner)
            msg += " (" + player_label(rej.holder_id) + ")";
        throttled_feed(msg);
        break;
    }
    case adv_editor_ext::K_ED_BLOB_CHUNK: {
        adv_editor_ext::BlobChunk chunk;
        if (!g_editor_full_fix || !chunk.read(r))
            return;
        if (is_ed_leader()) {
            if (from == me || !g_host.active() || chunk.session_id != g_host.state.session_id)
                return;
        } else if (is_ed_follower()) {
            if (from != ldr || !g_guest.synced || chunk.session_id != g_guest.state.session_id)
                return;
        } else {
            return;
        }
        // Key MultiBlobAssembler by wire sender (`from`: per-Follower on Leader, single Leader on Follower)
        // so last_completed_blob_id is monotonic across all actor_ids emitted by the Leader.
        uint8_t stream_owner = from;
        uint8_t blob_actor = is_ed_leader() ? from : chunk.actor_id;
        std::vector<uint8_t> assembled;
        if (!g_blob_assembler.push(stream_owner, chunk, assembled))
            return;
        uint8_t bkind = chunk.blob_kind;
        if (is_ed_leader() && bkind == adv_editor_ext::BLOB_RESOURCE &&
            g_host.is_stale_resource_blob(from, me, chunk.has_base_rev, chunk.base_rev)) {
            H->log(M, SK_WARN,
                   "adv_editor: rejecting stale BLOB_RESOURCE from peer %u (base_rev=%u != host_rev=%u); resending snapshot",
                   (unsigned)from, chunk.base_rev, g_host.state.rev);
            bool already_queued = false;
            for (const auto& j : g_native_jobs) {
                if (j.kind == NativeJobKind::SendSnapshotToPeer && j.actor_id == from) {
                    already_queued = true;
                    break;
                }
            }
            if (!already_queued) {
                NativeJob sjob;
                sjob.kind = NativeJobKind::SendSnapshotToPeer;
                sjob.actor_id = from;
                sjob.force_terraform = false;
                queue_native_job(std::move(sjob));
            }
            break;
        }
        if (is_ed_follower()) {
            if (adventure::is_self_echo(me, blob_actor)) {
                // Skip redundant self-echo reload ONLY if no intervening remote blob overwrote our local state
                // and Leader did not alter bytes during merge; otherwise apply to converge after T1/T2 races.
                auto cit = g_last_local_blob_crc.find(bkind);
                if (cit != g_last_local_blob_crc.end() && cit->second != 0u && cit->second == chunk.crc32)
                    break;
                g_last_local_blob_crc[bkind] = chunk.crc32;
            } else {
                g_last_local_blob_crc[bkind] = 0u;
            }
        }
        if (blob_actor != me || is_ed_follower())
            note_remote_editor_commit();
        // BUG-1816 (GD-49): On Leader, BLOB_TERRAFORM relays immediately to ALL followers (no `from` exclusion
        // so concurrent T1/T2 senders converge cleanly); BLOB_RESOURCE merges authoritative markers first.
        if (is_ed_leader() && bkind == adv_editor_ext::BLOB_TERRAFORM)
            send_editor_blob(bkind, assembled, 0xFF, 0xFF, from);
        if (!(is_ed_leader() && blob_actor == me) && local_drag_active() && !has_pending_test_play_job()) {
            g_deferred_blobs.enqueue(chunk.session_id, bkind, blob_actor, std::move(assembled), chunk.has_base_rev,
                                     chunk.base_rev);
            break;
        }
        NativeJob job;
        job.kind = (bkind == adv_editor_ext::BLOB_TERRAFORM) ? NativeJobKind::ApplyTerraformBlob
                                                             : NativeJobKind::ApplyResourceBlob;
        job.actor_id = blob_actor;
        job.session_id = chunk.session_id;
        job.rebroadcast_merged = (is_ed_leader() && bkind == adv_editor_ext::BLOB_RESOURCE);
        job.preserve_markers = true;
        job.has_base_rev = chunk.has_base_rev;
        job.base_rev = chunk.base_rev;
        job.blob = std::move(assembled);
        queue_native_job(std::move(job));
        break;
    }
    case adv_editor_ext::K_ED_TEST_PLAY: {
        adv_editor_ext::TestPlayMsg tp;
        if (!g_editor_full_fix || !tp.read(r) || !tp.entering_play)
            return;
        TestPlayAction act = decide_test_play_remote(is_ed_leader(), from == ldr);
        if (act == TestPlayAction::LeaderShowGuestRequest && from != me && g_host.active() &&
            tp.session_id == g_host.state.session_id) {
            // BUG-1816 (GD-64): Guest Test Play click notifies Leader instead of forcibly entering Test Play.
            if (C.feed)
                C.feed(player_label(from) + i18n::tr(" wants to Test Play"));
            H->log(M, SK_INFO, "adv_editor: guest %u requested Test Play (leader stays in Edit Mode)", (unsigned)from);
        } else if (act == TestPlayAction::FollowerEnterFromLeader && g_guest.synced &&
                   tp.session_id == g_guest.state.session_id) {
            g_test_play_ctx.reset();
            g_test_play_ctx.active = true;
            g_test_play_ctx.was_leader = false;
            g_test_play_ctx.leader_id = from;
            g_test_play_ctx.draft_key = tp.draft_key;
            g_test_play_ctx.session_id = tp.session_id;
            NativeJob job;
            job.kind = NativeJobKind::EnterTestPlay;
            queue_native_job(std::move(job));
        }
        break;
    }
    case adv_editor_ext::K_ED_META: {
        adv_editor_ext::AdventureMeta meta;
        if (!g_editor_full_fix || !meta.read(r))
            return;
        if (is_ed_leader() && from != me && g_host.active() && meta.session_id == g_host.state.session_id) {
            meta.actor_id = from;
            broadcast_editor_u8(adv_editor_ext::K_ED_META, meta, true, from);
            NativeJob job;
            job.kind = NativeJobKind::ApplyMeta;
            job.meta = std::move(meta);
            queue_native_job(std::move(job));
        } else if (is_ed_follower() && from == ldr && g_guest.synced && meta.session_id == g_guest.state.session_id) {
            if (!adventure::is_self_echo(me, meta.actor_id)) {
                NativeJob job;
                job.kind = NativeJobKind::ApplyMeta;
                job.meta = std::move(meta);
                queue_native_job(std::move(job));
            }
        }
        break;
    }
    default:
        break;
    }
}

static void handle_exit_test_play_msg(uint8_t from, const adv_editor_ext::TestPlayMsg& tp)
{
    if (!g_editor_full_fix || tp.entering_play != 0u)
        return;
    // Host relays an elected Guest Leader's exit-Test-Play notice to all other editor-capable peers
    // regardless of whether Host itself is in Edit Mode, Test Play, Space, or Menu.
    if (should_host_relay_exit_test_play(is_host(), from, tp.entering_play) && C.sess) {
        net::Writer inner;
        tp.write(inner);
        if (inner.data.size() <= adventure::ext::kMaxRelayPayload) {
            adventure::ext::RelayEnvelope env;
            env.target_peer = 0xFF;
            env.orig_sender = from;
            env.inner_kind = adv_editor_ext::K_ED_TEST_PLAY;
            env.reliable = 1u;
            env.payload = std::move(inner.data);
            for (const auto& p : C.sess->players()) {
                if (p.id != 0 && p.id != from && peer_reads_editor(p.id))
                    send_direct_u8(p.id, adv_editor_ext::K_ED_RELAY, env, true);
            }
        }
        // Do NOT return early: if Host itself is a Follower in Test Play of Guest Leader `from`,
        // fall through so Host exits Test Play cleanly as well.
    }
    bool in_tp = (game::mode_id() == modes::kScenario && modes::adventure_sub_mode() == 2);
    if (should_follower_exit_test_play(g_test_play_ctx, from, tp.session_id, tp.entering_play, in_tp)) {
        g_test_play_ctx.active = false;
        if (!g_exit_test_play_queued && H) {
            g_exit_test_play_queued = true;
            H->run_outside_frame(exit_test_play_task, nullptr);
        }
    }
}

void on_message(uint8_t from, net::Reader& r)
{
    if (!g_shared_editor_fix || !connected())
        return;
    uint8_t kind = r.u8();
    if (!r.ok())
        return;

    // BUG-1653: Editor presence, deterministic leader election, & Guest-to-Guest relay run even when Host is outside Edit Mode!
    if (kind == adv_editor_ext::K_ED_PRESENCE) {
        adv_editor_ext::EdPresence msg;
        if (!is_host() || from == 0 || !g_editor_full_fix || !msg.read(r))
            return;
        wire::Key3 prev_k;
        if (msg.active) {
            wire::Key3 ek = election_key_for(msg.draft_key);
            bool had_prev = g_ed_election.group_of(from, prev_k);
            // BUG-1790 (GAW-08): When an elected Guest Leader saves / Save-As's a shared draft,
            // migrate the whole election group prev_k -> ek so 3-4p followers never split off.
            if (msg.has_prev_draft_key && had_prev && prev_k != ek &&
                election_key_for(msg.prev_draft_key) == prev_k && g_ed_election.leader_of(prev_k) == from) {
                g_ed_election.migrate_group(prev_k, ek);
                host_broadcast_ed_leader_for(ek);
            } else {
                g_ed_election.join(from, ek);
                if (had_prev && prev_k != ek)
                    host_broadcast_ed_leader_for(prev_k);
                host_broadcast_ed_leader_for(ek);
            }
        } else {
            if (g_ed_election.leave(from, &prev_k))
                host_broadcast_ed_leader_for(prev_k);
        }
        return;
    }
    if (kind == adv_editor_ext::K_ED_LEADER) {
        adv_editor_ext::EdLeader info;
        if (!is_guest() || from != 0 || !g_editor_full_fix || !info.read(r))
            return;
        wire::Key3 local_dk = current_draft_key();
        wire::Key3 eff_ek = election_key_for(g_guest.effective_draft_key(local_dk));
        bool leader_migration = g_guest.accepts_draft_key(info.draft_key, local_dk) &&
                                (info.leader_id == 0 || info.leader_id == g_ed_leader_id);
        if (!in_edit_mode() ||
            (eff_ek != info.draft_key && election_key_for(local_dk) != info.draft_key && !leader_migration))
            return;
        if (leader_migration && info.leader_id != my_id() && info.draft_key != wire::Key3{0xED000001u, 0u, 0u} &&
            eff_ek != info.draft_key)
            g_guest.adopt_draft_key_if_needed(info.draft_key, local_dk);
        bool was_leader = is_ed_leader();
        uint8_t prev_ldr = g_ed_leader_id;
        g_ed_leader_id = info.leader_id;
        void* data = scenario_data();
        if (data) {
            bool keep_tp = has_pending_test_play_job();
            if (!was_leader && is_ed_leader()) {
                g_guest.reset();
                clear_local_editor_bindings(keep_tp, false, true);
                host_ensure_session(data);
                H->log(M, SK_INFO, "adv_editor: guest %u elected as Adventure Editor leader (members=%u)",
                       my_id(), (unsigned)info.active_count);
            } else if (was_leader && !is_ed_leader()) {
                g_host.reset();
                g_guest.reset();
                clear_local_editor_bindings(keep_tp, false, true);
                guest_send_hello_sync(local_dk);
            } else if (is_ed_follower() && prev_ldr != g_ed_leader_id) {
                g_guest.reset();
                clear_local_editor_bindings(keep_tp, false, true);
                guest_send_hello_sync(local_dk);
                H->log(M, SK_INFO, "adv_editor: follower switched to new editor leader %u", (unsigned)g_ed_leader_id);
            }
        }
        return;
    }
    if (kind == adv_editor_ext::K_ED_RELAY) {
        adventure::ext::RelayEnvelope env;
        if (!g_editor_full_fix || !env.read(r))
            return;
        if (is_host() && from != 0) {
            env.orig_sender = from;
            wire::Key3 ek;
            if (!g_ed_election.group_of(from, ek) || adventure::PeerElection::is_empty_key(ek))
                return;
            bool rel = (env.reliable != 0);
            if (env.target_peer == 0xFF) {
                for (uint8_t pid : g_ed_election.members_of(ek)) {
                    if (pid != 0 && pid != from && peer_reads_editor(pid))
                        send_direct_u8(pid, adv_editor_ext::K_ED_RELAY, env, rel);
                }
            } else if (env.target_peer != 0 && env.target_peer != from && peer_reads_editor(env.target_peer) &&
                       g_ed_election.has_member(ek, env.target_peer)) {
                send_direct_u8(env.target_peer, adv_editor_ext::K_ED_RELAY, env, rel);
            }
            return;
        }
        if (is_guest() && from == 0) {
            if (env.orig_sender == my_id())
                return;
            net::Reader inner(env.payload.data(), env.payload.size());
            if (env.inner_kind == adv_editor_ext::K_ED_TEST_PLAY) {
                net::Reader peek = inner;
                adv_editor_ext::TestPlayMsg tp;
                if (tp.read(peek) && should_intercept_exit_test_play(g_editor_full_fix, tp.entering_play)) {
                    handle_exit_test_play_msg(env.orig_sender, tp);
                    return;
                }
            }
            dispatch_editor_message(env.orig_sender, env.inner_kind, inner);
            return;
        }
        return;
    }
    if (kind == adv_editor_ext::K_ED_TEST_PLAY) {
        net::Reader peek = r;
        adv_editor_ext::TestPlayMsg tp;
        if (tp.read(peek) && should_intercept_exit_test_play(g_editor_full_fix, tp.entering_play)) {
            handle_exit_test_play_msg(from, tp);
            return;
        }
    }

    dispatch_editor_message(from, kind, r);
}

static void on_session_end()
{
    g_ed_election.reset();
    g_ed_presence_active = false;
    g_ed_presence_dk = {};
    g_test_play_ctx.reset();
    g_exit_test_play_queued = false;
    reset_state("session end", false);
}
LIFECYCLE_HOOK("adv_editor.session", lifecycle::kSessionEnd, -54, [](const lifecycle::Ctx&) { on_session_end(); }, false);

static void on_player_leave(uint8_t id)
{
    g_blob_assembler.erase_sender(id);
    g_blob_out_queues.erase_peer(id);
    g_host.history.erase(id);
    if (is_host()) {
        wire::Key3 old_k;
        if (g_ed_election.leave(id, &old_k))
            host_broadcast_ed_leader_for(old_k);
    }
    if (!is_ed_leader() || !g_host.active())
        return;
    auto freed = g_host.leases.release_player(id);
    for (const auto& e : freed) {
        wire::adv_editor::LeaseMsg lm{{g_host.state.draft_key, g_host.state.session_id},
                                      wire::adv_editor::LEASE_EXPIRED, e.uid, e.owner, 0};
        broadcast_editor(wire::adv_editor::K_LEASE, lm, true);
    }
}
LIFECYCLE_HOOK("adv_editor.leave", lifecycle::kPlayerLeave, 0,
               [](const lifecycle::Ctx& c) { on_player_leave(c.player); }, false);

static void tick_selection_lease(void* data, double now)
{
    if (!hooks_active() || !data)
        return;
    uint32_t sel_uid = native_selected_marker_uid(data);
    const LeaseTable& lt = is_ed_leader() ? g_host.leases : g_guest.leases;
    auto step = g_sel_leases.update(sel_uid, my_id(), lt, g_drag_leases, now);
    if (step.release_uid != 0)
        request_lease_local(step.release_uid, wire::adv_editor::LEASE_RELEASE);
    if (step.notify_conflict && step.conflict_holder != kNoOwner) {
        throttled_feed(std::string(i18n::tr("Adventure Editor: selected marker is currently leased by ")) +
                       player_label(step.conflict_holder));
    } else if (step.acquire_uid != 0) {
        request_lease_local(step.acquire_uid, wire::adv_editor::LEASE_ACQUIRE, false);
    }
}

// ---------------- Frame Tick & Init ----------------
void tick(double now)
{
    g_now = now;
    const size_t cur_cap = ga_marker_cap();
    g_host.max_markers = cur_cap;
    g_guest.max_markers = cur_cap;
    if (!callguard::state().armed) {
        g_applying = false;
        g_in_create_depth = 0;
    }
    if (!g_shared_editor_fix || !connected() || !in_edit_mode()) {
        bool leaving_for_test_play =
            g_shared_editor_fix && connected() && game::mode_id() == modes::kScenario &&
            modes::adventure_sub_mode() == 2;
        if (leaving_for_test_play && g_test_play_ctx.active)
            g_test_play_ctx.entered_play = true;
        if (!leaving_for_test_play && game::mode_id() != modes::kScenario) {
            g_test_play_ctx.reset();
            g_exit_test_play_queued = false;
        }
        if (leaving_for_test_play && !g_blob_out_queues.empty())
            drain_outgoing_blobs(true);
        if (connected() && is_host()) {
            wire::Key3 prev_k;
            if (g_ed_election.leave(0, &prev_k))
                host_broadcast_ed_leader_for(prev_k);
        } else if (connected() && is_guest() && g_ed_presence_active) {
            g_ed_presence_active = false;
            g_ed_presence_dk = {};
            if (g_editor_full_fix && host_reads_editor()) {
                adv_editor_ext::EdPresence p{{}, 0u};
                send_direct_u8(0, adv_editor_ext::K_ED_PRESENCE, p, true);
            }
        }
        if (g_host.active() || g_guest.synced || !g_uid_to_slot.empty() ||
            g_ed_leader_id != adventure::kNoLeader || !g_native_jobs.empty() ||
            g_blob_assembler.active_streams() > 0 || !g_blob_out_queues.empty())
            reset_state(!connected()
                            ? "disconnected"
                            : (!g_shared_editor_fix ? "fix off"
                                                    : (leaving_for_test_play ? "entered test play" : "left edit mode")),
                        connected() && !leaving_for_test_play, leaving_for_test_play);
        return;
    }

    void* data = scenario_data();
    if (!data)
        return;
    if (g_test_play_ctx.active && g_test_play_ctx.entered_play && !has_pending_test_play_job())
        g_test_play_ctx.reset();
    if (g_restore_lock_captain_valid && !is_native_history_open())
        restore_lock_captain_if_pending(data, /*from_tick=*/true);

    wire::Key3 dk = current_draft_key();
    wire::Key3 eff_dk = is_guest() ? g_guest.effective_draft_key(dk) : dk;
    wire::Key3 ek = election_key_for(eff_dk);

    // Maintain editor presence in Host's PeerElection (BUG-1653, BUG-1739)
    if (is_host() && g_editor_full_fix) {
        wire::Key3 prev_k;
        bool had_prev = g_ed_election.group_of(0, prev_k);
        if (!had_prev || prev_k != ek) {
            if (had_prev && prev_k != ek && g_last_data == data) {
                g_ed_election.migrate_group(prev_k, ek);
            } else {
                g_ed_election.join(0, ek);
                if (had_prev && prev_k != ek)
                    host_broadcast_ed_leader_for(prev_k);
            }
            host_broadcast_ed_leader_for(ek);
        }
    } else if (is_guest() && g_editor_full_fix && host_reads_editor()) {
        if (!g_ed_presence_active || g_ed_presence_dk != ek || (now - g_ed_last_presence) >= 5.0) {
            adv_editor_ext::EdPresence p{eff_dk, 1u};
            if (is_ed_leader() && g_ed_presence_active && g_ed_presence_dk != ek && g_last_data == data &&
                g_host.active()) {
                p.has_prev_draft_key = true;
                p.prev_draft_key = g_host.state.draft_key;
            }
            g_ed_presence_active = true;
            g_ed_presence_dk = ek;
            g_ed_last_presence = now;
            send_direct_u8(0, adv_editor_ext::K_ED_PRESENCE, p, true);
        }
    }

    drain_outgoing_blobs();
    if (!g_native_jobs.empty() && !g_native_drain_queued && scenario_loader_ready() && H) {
        g_native_drain_queued = true;
        H->run_outside_frame(drain_native_jobs_task, nullptr);
    }

    if (is_ed_leader()) {
        host_ensure_session(data);
        const uint8_t me = my_id();
        auto expired = g_host.leases.expire(now);
        for (const auto& e : expired) {
            if (e.owner == me)
                g_drag_leases.forget(e.uid);
            wire::adv_editor::LeaseMsg lm{{g_host.state.draft_key, g_host.state.session_id},
                                          wire::adv_editor::LEASE_EXPIRED, e.uid, e.owner, 0};
            broadcast_editor(wire::adv_editor::K_LEASE, lm, true);
        }
        // SGA-20: Never flush idle transforms, drop drag leases, or trigger deferred blob reloads while
        // Spore keeps native drag/paste EditHistory open; renew held drag leases during long pauses instead.
        if (!is_native_history_open()) {
            flush_dirty_transforms(false);
            release_settled_drag_leases(now);
            flush_deferred_blobs();
        } else {
            for (auto& [uid, pt] : g_dirty_xforms) {
                if (now - pt.last_lease_renew >= kLeaseRenewPeriodSec) {
                    pt.last_lease_renew = now;
                    request_lease_local(uid, wire::adv_editor::LEASE_ACQUIRE);
                    g_drag_leases.on_drag_acquire(uid, now);
                }
            }
        }
        tick_selection_lease(data, now);
    } else if (is_ed_follower()) {
        if (!host_reads_editor())
            return;
        if (g_last_data != data) {
            g_guest.reset();
            clear_local_editor_bindings();
            g_last_data = data;
            g_last_local_dk = dk;
            g_last_hello_sent = -1e9;
        } else if (g_last_local_dk != dk) {
            if (g_guest.synced)
                g_guest.adopt_draft_key_if_needed(g_guest.state.draft_key, dk);
            else
                g_last_hello_sent = -1e9;
            g_last_local_dk = dk;
        }
        g_guest.my_id = my_id();
        auto expired = g_guest.leases.expire(now);
        for (const auto& e : expired)
            if (e.owner == my_id())
                g_drag_leases.forget(e.uid);
        if (!g_guest.synced && now - g_last_hello_sent >= kHelloPeriodSec)
            guest_send_hello_sync(dk);
        if (g_guest.synced) {
            if (!is_native_history_open()) {
                if (!g_follower_staged_creates.empty())
                    flush_follower_staged_creates();
                flush_dirty_transforms(false);
                release_settled_drag_leases(now);
                flush_deferred_blobs();
            } else {
                for (auto& [uid, pt] : g_dirty_xforms) {
                    if (now - pt.last_lease_renew >= kLeaseRenewPeriodSec) {
                        pt.last_lease_renew = now;
                        request_lease_local(uid, wire::adv_editor::LEASE_ACQUIRE);
                        g_drag_leases.on_drag_acquire(uid, now);
                    }
                }
            }
            tick_selection_lease(data, now);
        }
    }
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);

    a_ScenarioModePtr = H->sym("App::cScenarioMode::ptr");
    a_ScenarioLoaderState = H->sym("SporeCoop::ScenarioLoader_State");
    a_SwitchToEditMode = H->sym("SporeCoop::ScenarioMode_SwitchToEditMode");
    a_ScenarioRequestReset = H->sym("SporeCoop::ScenarioRequest_Reset");
    a_StateManagerGet = H->sym("App::IStateManager::Get");
    a_GetEditAct = H->sym("SporeCoop::ScenarioEdit_GetAct");
    a_SetEditAct = H->sym("SporeCoop::ScenarioEdit_SetAct");
    a_GetNumActs = H->sym("SporeCoop::ScenarioData_GetNumActs");
    a_GetClass = H->sym("SporeCoop::ScenarioData_GetClass");
    a_CreateClass = H->sym("SporeCoop::ScenarioData_CreateClass");
    a_CanSave = H->sym("SporeCoop::ScenarioData_CanSave");
    a_EditHistorySingleton = H->sym("SporeCoop::ScenarioEditHistory_Singleton");
    a_CancelHistory = H->rebase(kEp1CancelHistoryEntry);
    a_CanPlacePaletteRet = H->rebase(kEp1CanPlacePaletteRet);
    a_PropManagerGet = H->rebase(kEp1PropManagerGet);
    a_PropManagerApplyParent = H->rebase(kEp1PropManagerApplyParent);
    a_SetCaptainRetInit = H->rebase(kEp1SetCaptainRetInit);
    a_SetCaptainRetMode = H->rebase(kEp1SetCaptainRetMode);

    a_TerraformWriteProps = H->sym("SporeCoop::ScenarioTerraform_WriteProps");
    a_TerraformLoadProps = H->sym("SporeCoop::ScenarioTerraform_LoadProps");
    a_TerraformApplyChanges = H->sym("SporeCoop::ScenarioTerraform_ApplyChanges");
    a_ResourceWrite = H->sym("SporeCoop::ScenarioResource_Write");
    a_ResourceRead = H->sym("SporeCoop::ScenarioResource_Read");
    a_ClearScene = H->sym("SporeCoop::ScenarioData_ClearScene");
    a_PrepareReload = H->sym("SporeCoop::ScenarioData_PrepareReload");
    a_RebuildScene = H->sym("SporeCoop::ScenarioData_RebuildScene");
    a_PostReload = H->sym("SporeCoop::ScenarioData_PostReload");
    a_RefreshUI = H->sym("SporeCoop::ScenarioEdit_RefreshUI");
    a_SelectionPtr = H->sym("SporeCoop::ScenarioEdit_SelectionPtr");
    a_EditStatePtr = H->sym("SporeCoop::ScenarioEdit_StatePtr");
    a_PropertyListCtor = H->sym("SporeCoop::PropertyList_Ctor");
    a_PropertyListWrite = H->sym("SporeCoop::PropertyList_Write");
    a_PropertyListRead = H->sym("SporeCoop::PropertyList_Read");
    a_PropertyListHasProperty = H->rebase(kEp1PropertyListHasProperty);
    a_PropertyListSetParent = H->sym("App::PropertyList::SetParent");
    a_MemoryStreamCtor = H->sym("SporeCoop::MemoryStream_Ctor");
    a_MemoryStreamSetOption = H->sym("SporeCoop::MemoryStream_SetOption");
    a_MemoryStreamGetData = H->sym("SporeCoop::MemoryStream_GetData");
    a_FixedMemoryStreamCtor = H->sym("SporeCoop::FixedMemoryStream_Ctor");
    a_UpdateModels = H->sym("SporeCoop::GameNounManager_UpdateModels");
    a_AppMessageMgrGet = H->sym("SporeCoop::App_MessageManager_Get");
    a_IMessageMgrGet = H->sym("App::IMessageManager::Get");

    if (uintptr_t a = H->rebase(kEp1CanPlaceClass))
        H->hook_create(M, (void*)a, (void*)h_CanPlaceClass, (void**)&o_CanPlaceClass);
    if (uintptr_t a = H->rebase(kEp1CanCloneObject))
        H->hook_create(M, (void*)a, (void*)h_CanCloneObject, (void**)&o_CanCloneObject);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_CreateMarker"))
        H->hook_create(M, (void*)a, (void*)h_CreateMarker, (void**)&o_CreateMarker);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_CloneMarker"))
        H->hook_create(M, (void*)a, (void*)h_CloneMarker, (void**)&o_CloneMarker);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_DeleteMarker"))
        H->hook_create(M, (void*)a, (void*)h_DeleteMarker, (void**)&o_DeleteMarker);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_SyncMarkerTransform"))
        H->hook_create(M, (void*)a, (void*)h_SyncMarkerTransform, (void**)&o_SyncMarkerTransform);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_AddAct"))
        H->hook_create(M, (void*)a, (void*)h_AddAct, (void**)&o_AddAct);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_DeleteAct"))
        H->hook_create(M, (void*)a, (void*)h_DeleteAct, (void**)&o_DeleteAct);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_SetCaptainAsset"))
        H->hook_create(M, (void*)a, (void*)h_SetCaptainAsset, (void**)&o_SetCaptainAsset);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_StartHistory"))
        H->hook_create(M, (void*)a, (void*)h_StartHistory, (void**)&o_StartHistory);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_CommitHistory"))
        H->hook_create(M, (void*)a, (void*)h_CommitHistory, (void**)&o_CommitHistory);
    if (a_CancelHistory)
        H->hook_create(M, (void*)a_CancelHistory, (void*)h_CancelHistory, (void**)&o_CancelHistory);
    if (uintptr_t a = H->rebase(kEp1RemoveClass))
        H->hook_create(M, (void*)a, (void*)h_RemoveClass, (void**)&o_RemoveClass);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioTerraform_CommitHistory"))
        H->hook_create(M, (void*)a, (void*)h_TerraformCommitHistory, (void**)&o_TerraformCommitHistory);
    if (uintptr_t a = H->rebase(kEp1TerraformSetPlanetTheme))
        H->hook_create(M, (void*)a, (void*)h_TerraformSetPlanetTheme, (void**)&o_TerraformSetPlanetTheme);
    if (uintptr_t a = H->rebase(kEp1TerraformSetMusic))
        H->hook_create(M, (void*)a, (void*)h_TerraformSetMusic, (void**)&o_TerraformSetMusic);
    if (uintptr_t a = H->rebase(kEp1ClearAdventure))
        H->hook_create(M, (void*)a, (void*)h_ClearAdventure, (void**)&o_ClearAdventure);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioMode_SwitchToPlayMode"))
        H->hook_create(M, (void*)a, (void*)h_SwitchToPlayMode, (void**)&o_SwitchToPlayMode);
    if (a_SwitchToEditMode)
        H->hook_create(M, (void*)a_SwitchToEditMode, (void*)h_SwitchToEditMode, (void**)&o_SwitchToEditMode);
    if (uintptr_t a = H->rebase(kEp1ScenarioDataSetName))
        H->hook_create(M, (void*)a, (void*)h_SetName, (void**)&o_SetName);
    if (uintptr_t a = H->rebase(kEp1ScenarioDataSetDesc))
        H->hook_create(M, (void*)a, (void*)h_SetDesc, (void**)&o_SetDesc);
    if (uintptr_t a = H->rebase(kEp1ScenarioDataSetTags))
        H->hook_create(M, (void*)a, (void*)h_SetTags, (void**)&o_SetTags);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioEditHistory_CanUndo"))
        H->hook_create(M, (void*)a, (void*)h_CanUndo, (void**)&o_CanUndo);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioEditHistory_CanRedo"))
        H->hook_create(M, (void*)a, (void*)h_CanRedo, (void**)&o_CanRedo);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioEditHistory_Undo"))
        H->hook_create(M, (void*)a, (void*)h_Undo, (void**)&o_Undo);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioEditHistory_Redo"))
        H->hook_create(M, (void*)a, (void*)h_Redo, (void**)&o_Redo);
    if (uintptr_t a = H->sym("SporeCoop::ScenarioData_Save"))
        H->hook_create(M, (void*)a, (void*)h_Save, (void**)&o_Save);
}

// ---------------- Console Command (`coop.adveditor`, SK_CMD_OUTSIDE_FRAME) ----------------
std::string command(const std::vector<std::string>& args)
{
    int sub = modes::adventure_sub_mode();
    void* data = scenario_data();
    bool active = in_edit_mode();
    const DraftState* st = is_ed_leader() ? (g_host.active() ? &g_host.state : nullptr)
                                          : (g_guest.synced ? &g_guest.state : nullptr);
    const LeaseTable* lt = is_ed_leader() ? &g_host.leases : &g_guest.leases;

    auto status_line = [&]() -> std::string {
        char buf[512];
        size_t native_cnt = active ? scan_native_markers(data).size() : 0;
        int acts = active ? native_num_acts(data) : 0;
        int can_save_reason = 0;
        bool can_save = (active && data && a_CanSave) ? skg::thiscall<bool>(a_CanSave, data, &can_save_reason) : false;
        uint8_t ud = is_ed_leader() ? g_host.undo_depth(my_id()) : g_guest.my_undo_depth;
        uint8_t rd = is_ed_leader() ? g_host.redo_depth(my_id()) : g_guest.my_redo_depth;
        snprintf(buf, sizeof buf,
                 "adveditor fix=%d full=%d mode=%s sub=%d(%s) role=%s leader=%u synced=%d session=%08X rev=%u "
                 "native_markers=%zu draft_markers=%zu acts=%d act=%d can_save=%d(%d) leases=%zu undo=%u redo=%u "
                 "tx=%u rx=%u snaps=%u/%u prev=%u/%u ltx=%u rejects=%u blobs=%u/%u testplay=%u rem_rev=%u def_blobs=%zu sel=%u\n",
                 (int)g_shared_editor_fix, (int)g_editor_full_fix, modes::mode_name(game::mode_id()), sub,
                 sub == 1 ? "edit" : (sub == 2 ? "play" : "none"),
                 is_ed_leader() ? (is_host() ? "host-leader" : "guest-leader")
                                : (is_ed_follower() ? "follower" : "solo"),
                 (unsigned)ed_leader_peer(), (int)(st != nullptr), st ? st->session_id : 0u, st ? st->rev : 0u,
                 native_cnt, st ? st->markers.size() : 0u, acts, active ? native_current_act() : -1, (int)can_save,
                 can_save_reason, lt ? lt->leases.size() : 0u, ud, rd, g_ops_tx, g_ops_rx, g_snaps_tx, g_snaps_rx,
                 g_previews_tx, g_previews_rx, g_leases_tx, g_rejects_rx, g_blobs_tx, g_blobs_rx, g_test_plays,
                 g_last_remote_blob_rev, g_deferred_blobs.size(), g_sel_leases.selected_uid);
        return buf;
    };

    if (args.empty() || args[0] == "status")
        return status_line();

    // `coop.adveditor enter [inst_hex] [group_hex]`:
    //   - If already in Scenario with Editor UI allocated ([sm+0x10] & [sm+0x14] non-null), switches preview -> Edit.
    //   - Otherwise (e.g. Galaxy Menu), launches native Adventure Editor via ScenarioRequest_Reset + IStateManager.
    if (args[0] == "enter") {
        if (game::mode_id() == modes::kScenario) {
            void* sm = scenario_mode();
            if (sm && skg::readable(sm, 0xD4) && skg::field<void*>(sm, 0x10) && skg::field<void*>(sm, 0x14) &&
                a_SwitchToEditMode) {
                if (modes::adventure_sub_mode() != 1)
                    skg::thiscall<void>(a_SwitchToEditMode, sm);
                return status_line();
            }
            return status_line() + "current Scenario was opened Play-only (no Editor UI); enter from Galaxy Menu\n";
        }
        if (!a_ScenarioRequestReset || !a_StateManagerGet)
            return "ScenarioRequest_Reset or IStateManager unavailable\n";
        // BUG-1880: End any active Galaxy intro cinematic before entering Adventure Editor so its input lock
        // does not leave the editor without controls (matches adventure.cpp / vote.cpp).
        world::end_cinematic("before adventure editor launch");
        uint32_t* req = skg::cdecl_call<uint32_t*>(a_ScenarioRequestReset);
        if (!req || !skg::readable(req, 0x30))
            return "ScenarioRequest_Reset returned null\n";
        if (args.size() >= 2 && args[1] != "new") {
            uint32_t inst = (uint32_t)strtoul(args[1].c_str(), nullptr, 16);
            uint32_t grp = args.size() >= 3 ? (uint32_t)strtoul(args[2].c_str(), nullptr, 16) : 0x408A0000u;
            req[0] = inst;
            req[1] = 0x030BDEE3u;
            req[2] = grp;
        }
        req[0x24 / 4] = 1u; // subMode = Edit
        req[0x28 / 4] = 0u; // entryKind = Edit/Create (allocates Editor UI controllers +0x10/+0x14)
        void* stm = skg::cdecl_call<void*>(a_StateManagerGet);
        if (!stm || !skg::readable(stm, 4))
            return "IStateManager null\n";
        uintptr_t vt = *(uintptr_t*)stm;
        if (!vt || !skg::readable((void*)(vt + 0x28), 4))
            return "IStateManager vtable unreadable\n";
        uintptr_t fn = *(uintptr_t*)(vt + 0x28);
        skg::thiscall<void>(fn, stm, 0x21851EBEu);
        return "launching Adventure Editor\n";
    }

    if (!active || !data)
        return status_line() + "not in Adventure Editor (submode must be 1)\n";

    if (args[0] == "snapshot") {
        if (!g_shared_editor_fix || !connected())
            return status_line() + "shared editor inactive\n";
        if (is_ed_leader()) {
            host_ensure_session(data);
            if (is_host()) {
                for (const auto& p : C.sess->players())
                    if (p.id != 0 && peer_reads_editor(p.id))
                        send_snapshot_to_peer(p.id);
            } else if (g_editor_full_fix) {
                broadcast_snapshot_chunks();
                std::vector<uint8_t> blob;
                if (serialize_authoritative_resource_for_broadcast(data, blob))
                    send_editor_blob(adv_editor_ext::BLOB_RESOURCE, blob);
                send_current_meta(data);
                if (g_terraform_dirty && scenario_loader_ready()) {
                    if (void* sm = scenario_mode(); sm && skg::readable(sm, 0x20)) {
                        if (void* tf = skg::field<void*>(sm, 0x18)) {
                            std::vector<uint8_t> tf_blob;
                            if (serialize_terraform_props(tf, tf_blob))
                                send_editor_blob(adv_editor_ext::BLOB_TERRAFORM, tf_blob);
                        }
                    }
                }
            }
            return status_line() + "snapshot broadcast\n";
        }
        wire::adv_editor::HelloSync hs{{g_guest.effective_draft_key(current_draft_key()), 0}, 0};
        send_to_peer(ed_leader_peer(), wire::adv_editor::K_HELLO_SYNC, hs, true);
        return status_line() + "snapshot requested\n";
    }

    if (args[0] == "markers") {
        std::string out = status_line();
        auto native = scan_native_markers(data);
        for (const auto& m : native) {
            uint32_t uid = 0;
            if (auto it = g_slot_to_uid.find(m.slot_idx); it != g_slot_to_uid.end())
                uid = it->second;
            uint8_t holder = (uid && lt) ? lt->holder_of(uid, g_now) : kNoOwner;
            char ln[220];
            snprintf(ln, sizeof ln,
                     "  uid=%u slot=%u class=%d key=%08X:%08X:%08X pos=(%.2f %.2f %.2f) scale=%.2f lease=%d\n",
                     uid, m.slot_idx, m.class_id, m.class_key.v[0], m.class_key.v[1], m.class_key.v[2],
                     m.pos[0], m.pos[1], m.pos[2], m.scale, holder == kNoOwner ? -1 : (int)holder);
            out += ln;
        }
        return out;
    }

    if (args[0] == "create" && args.size() >= 5) {
        int32_t cid = -1;
        wire::Key3 ck;
        if (args[1] == "auto") {
            cid = native_first_class_id(data);
            ck = native_class_key(data, cid);
        } else {
            uint32_t val = (uint32_t)strtoul(args[1].c_str(), nullptr, 16);
            if (val < 1024 && a_GetClass && skg::thiscall<void*>(a_GetClass, data, (int)val)) {
                cid = (int32_t)val;
                ck = native_class_key(data, cid);
            } else {
                ck.v[0] = val;
                cid = resolve_or_create_class(data, -1, ck);
                if (cid >= 0)
                    ck = native_class_key(data, cid);
            }
        }
        if (cid < 0)
            return status_line() + "no valid scenario class for " + args[1] + "\n";

        float pos[3] = {(float)atof(args[2].c_str()), (float)atof(args[3].c_str()), (float)atof(args[4].c_str())};
        float rot[4] = {0.f, 0.f, 0.f, 1.f};
        float scale = args.size() >= 6 ? (float)atof(args[5].c_str()) : 1.f;
        if (!wire::adv_editor::valid_pos(pos) || !wire::adv_editor::valid_scale(scale))
            return status_line() + "invalid position or scale\n";
        if (marker_pool_at_limit(data, "command create"))
            return status_line() + "refused: native marker pool limit reached (1024)\n";

        if (!hooks_active()) {
            // Solo or fix-off: create natively without replication
            void* m = o_CreateMarker ? o_CreateMarker(data, (int)cid, pos, rot, scale) : nullptr;
            if (!m)
                return status_line() + "native CreateMarker failed\n";
            char ln[128];
            snprintf(ln, sizeof ln, "created local slot=%u class=%d pos=(%.2f %.2f %.2f)\n",
                     skg::field<uint32_t>(m, kMarkerSlotIdxOff), cid, pos[0], pos[1], pos[2]);
            return status_line() + ln;
        }

        wire::adv_editor::OpData op;
        op.kind = wire::adv_editor::OP_CREATE_MARKER;
        op.uid = 0;
        op.class_id = cid;
        op.key = ck;
        op.act = (uint8_t)std::clamp(native_current_act(), 0, (int)wire::adv_editor::kMaxActs - 1);
        for (int i = 0; i < 3; i++)
            op.pos[i] = pos[i];
        for (int i = 0; i < 4; i++)
            op.rot[i] = rot[i];
        op.scale = scale;

        if (is_ed_leader()) {
            wire::adv_editor::OpApplied applied;
            if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied))
                return status_line() + "create rejected\n";
            g_undo_router.on_synced_op_committed_directly();
            {
                callguard::Hold applying(g_applying);
                apply_op_native_now(data, applied);
            }
            char ln[128];
            snprintf(ln, sizeof ln, "created uid=%u rev=%u class=%d pos=(%.2f %.2f %.2f)\n",
                     applied.op.uid, applied.rev, cid, pos[0], pos[1], pos[2]);
            return status_line() + ln;
        }
        uint32_t req_id = guest_send_op_req(op);
        if (req_id != 0)
            g_undo_router.on_synced_op_committed_directly();
        char ln[96];
        snprintf(ln, sizeof ln, "create requested client_op=%u\n", req_id);
        return status_line() + ln;
    }

    if (args[0] == "move" && args.size() >= 5) {
        uint32_t uid = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        float pos[3] = {(float)atof(args[2].c_str()), (float)atof(args[3].c_str()), (float)atof(args[4].c_str())};
        float rot[4] = {0.f, 0.f, 0.f, 1.f};
        float scale = args.size() >= 6 ? (float)atof(args[5].c_str()) : 1.f;
        if (!wire::adv_editor::valid_pos(pos) || !wire::adv_editor::valid_scale(scale))
            return status_line() + "invalid position or scale\n";
        if (st) {
            if (auto mit = st->markers.find(uid); mit != st->markers.end()) {
                for (int i = 0; i < 4; i++)
                    rot[i] = mit->second.rot[i];
                if (args.size() < 6)
                    scale = mit->second.scale;
            }
        }
        if (!hooks_active()) {
            void* m = find_native_marker_by_slot(data, uid);
            if (!m)
                return status_line() + "local marker not found\n";
            write_marker_transform_native(data, m, pos, rot, scale, true);
            return status_line() + "moved local marker\n";
        }
        request_lease_local(uid, wire::adv_editor::LEASE_ACQUIRE);
        wire::adv_editor::OpData op;
        op.kind = wire::adv_editor::OP_TRANSFORM_MARKER;
        op.uid = uid;
        for (int i = 0; i < 3; i++)
            op.pos[i] = pos[i];
        for (int i = 0; i < 4; i++)
            op.rot[i] = rot[i];
        op.scale = scale;
        if (is_ed_leader()) {
            wire::adv_editor::OpApplied applied;
            wire::adv_editor::OpReject rej;
            if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied, &rej))
                return status_line() + std::string("move rejected: ") + reject_name(rej.reason) + "\n";
            g_undo_router.on_synced_op_committed_directly();
            {
                callguard::Hold applying(g_applying);
                apply_op_native_now(data, applied);
            }
            char ln[128];
            snprintf(ln, sizeof ln, "moved uid=%u rev=%u pos=(%.2f %.2f %.2f)\n", uid, applied.rev, pos[0], pos[1], pos[2]);
            return status_line() + ln;
        }
        uint32_t req_id = guest_send_op_req(op);
        if (req_id != 0)
            g_undo_router.on_synced_op_committed_directly();
        char ln[96];
        snprintf(ln, sizeof ln, "move requested uid=%u client_op=%u\n", uid, req_id);
        return status_line() + ln;
    }

    if (args[0] == "delete" && args.size() >= 2) {
        uint32_t uid = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        if (!hooks_active()) {
            void* m = find_native_marker_by_slot(data, uid);
            if (!m || !o_DeleteMarker)
                return status_line() + "local marker not found\n";
            o_DeleteMarker(data, m);
            return status_line() + "deleted local marker\n";
        }
        wire::adv_editor::OpData op;
        op.kind = wire::adv_editor::OP_DELETE_MARKER;
        op.uid = uid;
        if (is_ed_leader()) {
            wire::adv_editor::OpApplied applied;
            wire::adv_editor::OpReject rej;
            if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied, &rej))
                return status_line() + std::string("delete rejected: ") + reject_name(rej.reason) + "\n";
            g_undo_router.on_synced_op_committed_directly();
            {
                callguard::Hold applying(g_applying);
                apply_op_native_now(data, applied);
            }
            char ln[96];
            snprintf(ln, sizeof ln, "deleted uid=%u rev=%u\n", uid, applied.rev);
            return status_line() + ln;
        }
        uint32_t req_id = guest_send_op_req(op);
        if (req_id != 0)
            g_undo_router.on_synced_op_committed_directly();
        char ln[96];
        snprintf(ln, sizeof ln, "delete requested uid=%u client_op=%u\n", uid, req_id);
        return status_line() + ln;
    }

    if (args[0] == "undo" || args[0] == "redo") {
        bool is_u = (args[0] == "undo");
        if (!hooks_active()) {
            void* hist = (void*)a_EditHistorySingleton;
            if (hist && (is_u ? o_Undo : o_Redo))
                (is_u ? o_Undo : o_Redo)(hist);
            return status_line() + (is_u ? "local undo\n" : "local redo\n");
        }
        wire::adv_editor::OpData op;
        op.kind = is_u ? wire::adv_editor::OP_UNDO : wire::adv_editor::OP_REDO;
        if (is_ed_leader()) {
            if (is_u && g_host.undo_restores_resource())
                return status_line() + (queue_deleted_act_restore() ? "undo queued\n" : "undo rejected\n");
            wire::adv_editor::OpApplied applied;
            wire::adv_editor::OpReject rej;
            if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied, &rej))
                return status_line() + std::string(args[0]) + " rejected: " + reject_name(rej.reason) + "\n";
            if (is_u) {
                if (!g_undo_router.undo_stack.empty() && g_undo_router.undo_stack.back() == UndoRoute::Synced)
                    g_undo_router.consume_undo(UndoRoute::Synced);
            } else {
                if (!g_undo_router.redo_stack.empty() && g_undo_router.redo_stack.back() == UndoRoute::Synced)
                    g_undo_router.consume_redo(UndoRoute::Synced);
            }
            {
                callguard::Hold applying(g_applying);
                apply_op_native_now(data, applied);
            }
            char ln[96];
            snprintf(ln, sizeof ln, "%s applied rev=%u op_kind=%u uid=%u\n", args[0].c_str(), applied.rev,
                     applied.op.kind, applied.op.uid);
            return status_line() + ln;
        }
        if (!g_pending_undo_ops.empty())
            return status_line() + std::string(args[0]) + " already pending\n";
        uint32_t req_id = guest_send_op_req(op);
        if (req_id != 0)
            g_pending_undo_ops[req_id] = is_u;
        char ln[96];
        snprintf(ln, sizeof ln, "%s requested client_op=%u\n", args[0].c_str(), req_id);
        return status_line() + ln;
    }

    if (args[0] == "act" && args.size() >= 2) {
        if (args[1] == "add") {
            int idx = args.size() >= 3 ? atoi(args[2].c_str()) : native_num_acts(data);
            if (!hooks_active()) {
                int r = o_AddAct ? o_AddAct(data, std::clamp(idx, 1, native_num_acts(data))) : -1;
                char ln[64];
                snprintf(ln, sizeof ln, "local act add -> %d\n", r);
                return status_line() + ln;
            }
            wire::adv_editor::OpData op;
            op.kind = wire::adv_editor::OP_ADD_ACT;
            op.act = (uint8_t)std::clamp(idx, 1, (int)wire::adv_editor::kMaxActs - 1);
            if (is_ed_leader()) {
                wire::adv_editor::OpApplied applied;
                if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied))
                    return status_line() + "act add rejected\n";
                g_undo_router.on_synced_op_committed_directly();
                {
                    callguard::Hold applying(g_applying);
                    apply_op_native_now(data, applied);
                }
                remember_act_resource(data);
                return status_line() + "act added\n";
            }
            guest_send_op_req(op);
            return status_line() + "act add requested\n";
        }
        if (args[1] == "delete" && args.size() >= 3) {
            int idx = atoi(args[2].c_str());
            if (!hooks_active()) {
                if (o_DeleteAct)
                    o_DeleteAct(data, idx);
                return status_line() + "local act deleted\n";
            }
            if (!is_ed_leader())
                return status_line() + "act delete rejected: only the Editor Leader can delete acts\n";
            wire::adv_editor::OpData op;
            op.kind = wire::adv_editor::OP_DELETE_ACT;
            op.act = (uint8_t)std::clamp(idx, 0, (int)wire::adv_editor::kMaxActs - 1);
            std::vector<uint8_t> pre_blob;
            if (!serialize_authoritative_resource_for_broadcast(data, pre_blob))
                return status_line() + "act delete rejected: snapshot failed\n";
            wire::adv_editor::OpApplied applied;
            if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied, nullptr, &pre_blob))
                return status_line() + "act delete rejected\n";
            g_undo_router.on_synced_op_committed_directly(g_last_remote_blob_rev);
            {
                callguard::Hold applying(g_applying);
                apply_op_native_now(data, applied);
            }
            remember_act_resource(data);
            return status_line() + "act deleted\n";
        }
    }

    if (args[0] == "captain" && args.size() >= 2) {
        wire::Key3 k;
        k.v[0] = (uint32_t)strtoul(args[1].c_str(), nullptr, 16);
        k.v[1] = args.size() >= 3 ? (uint32_t)strtoul(args[2].c_str(), nullptr, 16) : 0x2B978C46u;
        k.v[2] = args.size() >= 4 ? (uint32_t)strtoul(args[3].c_str(), nullptr, 16) : 0x40626200u;
        if (!hooks_active()) {
            if (o_SetCaptainAsset)
                o_SetCaptainAsset(data, k.v);
            return status_line() + "local captain set\n";
        }
        if (!is_ed_leader())
            return status_line() + "captain set rejected: only the Editor Leader can change the captain\n";
        wire::adv_editor::OpData op;
        op.kind = wire::adv_editor::OP_SET_CAPTAIN;
        op.key = k;
        wire::adv_editor::OpApplied applied;
        if (!host_commit_and_broadcast(my_id(), 0, op, false, &applied))
            return status_line() + "captain set rejected\n";
        g_undo_router.on_synced_op_committed_directly(g_last_remote_blob_rev);
        {
            callguard::Hold applying(g_applying);
            apply_op_native_now(data, applied);
        }
        return status_line() + "captain updated\n";
    }

    if (args[0] == "lease" && args.size() >= 2) {
        uint32_t uid = (uint32_t)strtoul(args[1].c_str(), nullptr, 10);
        bool rel = (args.size() >= 3 && args[2] == "release");
        bool take = (args.size() >= 3 && args[2] == "take");
        request_lease_local(uid, rel ? wire::adv_editor::LEASE_RELEASE : wire::adv_editor::LEASE_ACQUIRE,
                            take && is_ed_leader());
        char ln[96];
        snprintf(ln, sizeof ln, "lease %s uid=%u\n", rel ? "release" : (take ? "take" : "acquire"), uid);
        return status_line() + ln;
    }

    return status_line() +
           "usage: coop.adveditor [status | enter | snapshot | markers | create <class|auto> <x> <y> <z> [scale] | "
           "move <uid> <x> <y> <z> [scale] | delete <uid> | undo | redo | act add [i] | act delete <i> | "
           "captain <inst_hex> [type_hex] [group_hex] | lease <uid> [release]]\n";
}

} // namespace adv_editor
