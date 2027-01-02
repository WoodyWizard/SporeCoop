/*
 * SporeCoop Modding SDK - Public C99/C11 Cross-Compiler ABI
 *
 * Stable, append-only C interface between coop.dll and third-party mods.
 * Designed for 100% binary compatibility between 32-bit MSVC (Spore ModAPI SDK)
 * and 32-bit MinGW-Clang (i686-w64-mingw32, SporeCoop / Ribosome), as well as
 * portable Linux host unit testing.
 *
 * Dual entry-point model:
 *   1. Native SporeCoop SDK DLLs (mods/coop_mods/<id>/):
 *      Export:
 *        SC_MOD_EXPORT const ScModInfo* SC_CDECL sporecoop_mod_main(const ScModApi* api, ScModHandle self);
 *      Optional:
 *        SC_MOD_EXPORT int32_t SC_CDECL sporecoop_mod_can_unload(void);
 *   2. External MSVC ModAPI / Ribosome bridge ("shim"):
 *      Call sporecoop_try_connect(SC_MOD_ABI_VERSION) at startup (or first frame).
 *      Returns NULL cleanly in single-player when coop.dll is not loaded.
 *
 * ABI rules:
 *   - All exports and callbacks use extern "C" and explicit SC_CDECL (__cdecl on Win32).
 *   - POD structs only; fixed-width integer types; uint8_t booleans (0 or 1, never C++ bool).
 *   - Never pass STL/EASTL containers, C++ classes, or exceptions across the DLL boundary.
 *   - Never free memory allocated by another DLL: use caller-owned buffers or destroy(user).
 *   - Always guard newer ScModApi fields with SC_SDK_HAS(api, field).
 *   - Everything that touches game objects, UTFWin, or DBPF must run on the game main thread
 *     outside Present() (see api->inside_frame() and api->run_outside_frame()).
 */
#ifndef SPORECOOP_MOD_SDK_H
#define SPORECOOP_MOD_SDK_H

#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#if defined(_WIN32) && !defined(SC_NO_WINDOWS_H)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* =========================================================================
 * 0. Version, Calling Conventions, Feature Checks & Common Constants
 * ========================================================================= */

#define SC_MOD_ABI_VERSION 1u
#define SC_MOD_ABI_MINOR   1u

#define SC_MOD_MAIN_SYMBOL            "sporecoop_mod_main"
#define SC_MOD_CAN_UNLOAD_SYMBOL      "sporecoop_mod_can_unload"
#define SC_GET_API_SYMBOL             "sporecoop_get_api"
#define SC_SPOREKIT_FIND_EXPORT_SYMBOL "sporekit_find_mod_export"

#if defined(_WIN32) || defined(__CYGWIN__)
#  define SC_CDECL __cdecl
#  define SC_MOD_EXPORT __declspec(dllexport)
#else
#  define SC_CDECL
#  if defined(__GNUC__) || defined(__clang__)
#    define SC_MOD_EXPORT __attribute__((visibility("default")))
#  else
#    define SC_MOD_EXPORT
#  endif
#endif

#if defined(__GNUC__) || defined(__clang__)
#  define SC_PRINTF(f, a) __attribute__((format(printf, f, a)))
#else
#  define SC_PRINTF(f, a)
#endif

/* Append-only ABI checks (mirrors sk_host_has in sporekit.h). */
#define SC_SDK_HAS(api, field) \
    ((api) != NULL && (api)->struct_size >= (uint32_t)(offsetof(ScModApi, field) + sizeof((api)->field)) && (api)->field != NULL)

#define SC_STRUCT_HAS(ptr, Type, field) \
    ((ptr) != NULL && (ptr)->struct_size >= (uint32_t)(offsetof(Type, field) + sizeof((ptr)->field)))

/* Handle sentinels and protocol/storage limits. */
#define SC_MOD_HANDLE_INVALID      ((ScModHandle)0u)
#define SC_CHANNEL_ID_INVALID      ((ScChannelId)0u)
#define SC_HOOK_HANDLE_INVALID     ((ScHookHandle)0ull)
#define SC_HOTKEY_HANDLE_INVALID   ((ScHotkeyHandle)0u)
#define SC_SUB_HANDLE_INVALID      ((ScSubHandle)0u)
#define SC_WOBJ_SUB_INVALID        0ull
#define SC_SIDECAR_SUB_INVALID     0ull

#define SC_PEER_HOST               0u
#define SC_PEER_INVALID            0xFFu
#define SC_MAX_PLAYERS             4u
#define SC_MAX_MOD_ID_LEN          36u
#define SC_MAX_MOD_VERSION_LEN     31u
#define SC_NET_MAX_RELIABLE_BYTES  65535u
#define SC_NET_MAX_UNRELIABLE_BYTES 1140u
#define SC_STORE_MAX_MOD_BYTES     32768u
#define SC_BLOB_MAX_BYTES          (8u * 1024u * 1024u)
#define SC_WORLD_FILE_MAX_BYTES    (4u * 1024u * 1024u)
#define SC_WORLD_FILE_MAX_MOD_BYTES (32u * 1024u * 1024u)
#define SC_WOBJ_MAX_CUSTOM_BYTES   512u
#define SC_WOBJ_MAX_PER_MOD        4096u
#define SC_SIDECAR_MAX_META_BYTES  8192u

/* Opaque fixed-width handles (safe across 32-bit/64-bit and isolated DLL heaps). */
typedef uint32_t ScModHandle;
typedef uint32_t ScChannelId;
typedef uint64_t ScHookHandle;
typedef uint32_t ScHotkeyHandle;
typedef uint32_t ScSubHandle;

/* Status codes returned by ScModApi functions (0 = success, < 0 = error). */
typedef enum ScResult {
    SC_OK                   =  0,
    SC_ERR_INVALID_ARG      = -1,
    SC_ERR_NOT_FOUND        = -2,
    SC_ERR_ALREADY_EXISTS   = -3,
    SC_ERR_LIMIT_REACHED    = -4,
    SC_ERR_PERMISSION       = -5,
    SC_ERR_RATE_LIMITED     = -6,
    SC_ERR_TOO_LARGE        = -7,
    SC_ERR_NOT_IN_SESSION   = -8,
    SC_ERR_UNSUPPORTED      = -9,
    SC_ERR_BUFFER_TOO_SMALL = -10,
    SC_ERR_CONFLICT         = -11,
    SC_ERR_INTERNAL         = -12
} ScResult;

/* Basic value structs. */
typedef struct ScVec3 {
    float x;
    float y;
    float z;
} ScVec3;

typedef struct ScQuat {
    float x;
    float y;
    float z;
    float w;
} ScQuat;

/* Spore DBPF resource key in SporeCoop's canonical (instance, type, group) order. */
typedef struct ScResourceKey {
    uint32_t instance;
    uint32_t type;
    uint32_t group;
} ScResourceKey;

/*
 * Opaque handle to a live Spore game object, backed internally by game::LiveRef.
 * Never dereference raw_hint directly across frames; call api->entity_resolve(handle).
 */
typedef struct ScEntityHandle {
    uint32_t  serial;   /* cGameData::mID captured at acquisition */
    uint32_t  noun;     /* Spore noun ID (0 if unspecified) */
    uintptr_t raw_hint; /* Non-owning engine pointer hint verified against serial+noun */
} ScEntityHandle;

/* Ownership-safe callback destructor (invoked exactly once outside internal locks). */
typedef void (SC_CDECL *ScDestroyFn)(void* user);
typedef void (SC_CDECL *ScTaskFn)(void* user);

/* =========================================================================
 * 1. Domain 1: Manifest, Registration, Claims & Query
 * ========================================================================= */

typedef enum ScModKind {
    SC_MOD_KIND_UNKNOWN         = 0,
    SC_MOD_KIND_SDK_DLL         = 1,
    SC_MOD_KIND_MODAPI_BRIDGE   = 2,
    SC_MOD_KIND_PACKAGE         = 3,
    SC_MOD_KIND_HYBRID          = 4,
    SC_MOD_KIND_EXTERNAL_LOADER = 5
} ScModKind;

typedef enum ScModTier {
    SC_MOD_TIER_CLIENT_ONLY   = 0,
    SC_MOD_TIER_ASSET_COMPAT  = 1,
    SC_MOD_TIER_GAMEPLAY_SYNC = 2
} ScModTier;

typedef enum ScMismatchPolicy {
    SC_MISMATCH_WARN   = 0,
    SC_MISMATCH_STRICT = 1,
    SC_MISMATCH_ALLOW  = 2
} ScMismatchPolicy;

typedef enum ScModInfoFlags {
    SC_MOD_FLAG_NONE           = 0u,
    SC_MOD_FLAG_HOT_RELOADABLE = 1u << 0,
    SC_MOD_FLAG_HOST_ONLY      = 1u << 1,
    SC_MOD_FLAG_HAS_OPTIONS    = 1u << 2,
    SC_MOD_FLAG_USES_NET       = 1u << 3,
    SC_MOD_FLAG_USES_STORE     = 1u << 4
} ScModInfoFlags;

typedef enum ScPeerModState {
    SC_PEER_MOD_UNKNOWN          = 0,
    SC_PEER_MOD_MATCHED          = 1,
    SC_PEER_MOD_MISSING          = 2,
    SC_PEER_MOD_EXTRA            = 3,
    SC_PEER_MOD_VERSION_MISMATCH = 4,
    SC_PEER_MOD_HASH_MISMATCH    = 5,
    SC_PEER_MOD_CLIENT_ONLY      = 6
} ScPeerModState;

typedef struct ScModInfo {
    uint32_t    abi_version; /* SC_MOD_ABI_VERSION (1) */
    uint32_t    struct_size; /* sizeof(ScModInfo) */
    const char* id;          /* Canonical id: ^[a-z0-9][a-z0-9._-]{1,35}$ */
    const char* name;        /* Display name (UTF-8) */
    const char* version;     /* Semver string, e.g. "1.0.0" */
    const char* author;      /* Author string (UTF-8, optional) */
    const char* description; /* Short summary (UTF-8, optional) */
    uint32_t    kind;        /* ScModKind */
    uint32_t    tier;        /* ScModTier */
    uint32_t    flags;       /* Bitmask of ScModInfoFlags */
    uint32_t    _pad0;
    void (SC_CDECL *on_unload)(void); /* Optional teardown callback before DLL unload */
} ScModInfo;

/* Optional extended descriptor passed to register_mod() by bridge/external mods. */
typedef struct ScModDescriptor {
    uint32_t           struct_size;      /* sizeof(ScModDescriptor) */
    uint32_t           claim_count;
    const char* const* claims;           /* Exclusive subsystem claims, e.g. "combat.damage" */
    uint32_t           dep_count;
    uint32_t           _pad0;
    const char* const* dep_ids;          /* Required mod IDs */
    const char* const* dep_min_versions; /* Parallel array of min semver strings (entries may be NULL) */
    const char*        min_coop_version; /* Optional minimum SporeCoop version */
    uint64_t           content_hash64;   /* Optional custom content digest (0 = auto) */
} ScModDescriptor;

/* Snapshot of a registered/discovered mod returned by get_mod_at / find_mod. */
typedef struct ScModQueryInfo {
    uint32_t struct_size;    /* Caller initializes to sizeof(ScModQueryInfo) */
    uint32_t kind;           /* ScModKind */
    uint32_t tier;           /* ScModTier */
    uint32_t flags;          /* ScModInfoFlags */
    uint64_t content_hash64; /* Effective content/gameplay hash */
    uint8_t  enabled;        /* 0 or 1 */
    uint8_t  loaded;         /* 0 or 1 */
    uint8_t  has_conflict;   /* 0 or 1 */
    uint8_t  restart_needed; /* 0 or 1 */
    uint32_t _pad0;
    char     id[40];         /* NUL-terminated UTF-8 */
    char     name[96];       /* NUL-terminated UTF-8 */
    char     version[32];    /* NUL-terminated UTF-8 */
    char     author[64];     /* NUL-terminated UTF-8 */
} ScModQueryInfo;

/* Per-peer compatibility view for a given mod returned by peer_mod_status. */
typedef struct ScPeerModInfo {
    uint32_t struct_size;    /* Caller initializes to sizeof(ScPeerModInfo) */
    uint32_t peer_id;        /* Peer ID (0 = host, 1..3 = guests) */
    uint32_t state;          /* ScPeerModState */
    uint32_t peer_tier;      /* ScModTier reported by peer */
    uint64_t peer_hash64;    /* Hash reported by peer (0 if missing) */
    char     peer_version[32]; /* Peer's version string (empty if missing) */
} ScPeerModInfo;

/* =========================================================================
 * 2. Domain 2: Session, Roster, Authority & Stage
 * ========================================================================= */

typedef enum ScStageId {
    SC_STAGE_NONE      = 0,
    SC_STAGE_MENU      = 1,
    SC_STAGE_CELL      = 2,
    SC_STAGE_CREATURE  = 3,
    SC_STAGE_TRIBE     = 4,
    SC_STAGE_CIV       = 5,
    SC_STAGE_SPACE     = 6,
    SC_STAGE_ADVENTURE = 7,
    SC_STAGE_EDITOR    = 8,
    SC_STAGE_LOAD      = 9
} ScStageId;

typedef enum ScSessionRole {
    SC_ROLE_SOLO  = 0,
    SC_ROLE_HOST  = 1,
    SC_ROLE_GUEST = 2
} ScSessionRole;

typedef struct ScSessionInfo {
    uint32_t struct_size;     /* Caller initializes to sizeof(ScSessionInfo) */
    uint32_t role;            /* ScSessionRole (0=solo, 1=host, 2=guest) */
    uint32_t local_peer_id;   /* 0 for host, 1..3 for guests, SC_PEER_INVALID if solo */
    uint32_t peer_count;      /* Connected players including self (1 in solo) */
    uint32_t stage;           /* ScStageId */
    uint32_t raw_mode_id;     /* Spore cGameModeManager mode ID (e.g. 0x1654C01) */
    uint32_t world_id;        /* CRC32 of current save/world name (0 if none) */
    uint32_t mismatch_policy; /* ScMismatchPolicy */
    uint64_t session_tick;    /* Monotonic tick/frame index within session */
    uint8_t  in_session;      /* 0 or 1 */
    uint8_t  is_rivals;       /* 0 or 1 */
    uint8_t  paused;          /* 0 or 1 */
    uint8_t  _pad0;
    uint32_t _pad1;
    char     world_name[128]; /* Current planet/world name (UTF-8) */
} ScSessionInfo;

typedef struct ScPeerInfo {
    uint32_t struct_size;     /* Caller initializes to sizeof(ScPeerInfo) */
    uint32_t peer_id;         /* 0 = host, 1..3 = guest */
    uint32_t stage;           /* ScStageId */
    uint32_t raw_mode_id;     /* Spore mode ID */
    uint32_t rtt_ms;          /* Round-trip latency in milliseconds */
    uint32_t place_id;        /* Current place/planet/adventure ID */
    uint8_t  is_host;         /* 0 or 1 */
    uint8_t  is_local;        /* 0 or 1 */
    uint8_t  connected;       /* 0 or 1 */
    uint8_t  has_mod_cap;     /* 1 if peer negotiated CAP_MODS */
    uint32_t _pad0;
    char     name[64];        /* Player display name (UTF-8) */
    char     player_key[40];  /* Persistent player store key ("host" or "s:<hex>") */
} ScPeerInfo;

/* =========================================================================
 * 3. Domain 3: Namespaced Custom Net & Sync Config
 * ========================================================================= */

typedef enum ScNetChannelFlags {
    SC_NET_CH_NONE           = 0u,
    SC_NET_CH_RELIABLE       = 1u << 0, /* Allow reliable ordered packets (up to 65535 B) */
    SC_NET_CH_UNRELIABLE     = 1u << 1, /* Allow unreliable single-datagram packets (up to 1140 B) */
    SC_NET_CH_HOST_ONLY_SEND = 1u << 2  /* Reject guest-originated packets on this channel */
} ScNetChannelFlags;

typedef enum ScNetSendFlags {
    SC_NET_SEND_RELIABLE   = 0u,       /* Default: reliable ordered */
    SC_NET_SEND_UNRELIABLE = 1u << 0   /* Unreliable single datagram (<= 1140 bytes) */
} ScNetSendFlags;

typedef void (SC_CDECL *ScNetRecvFn)(
    void*          user,
    uint32_t       from_peer_id,
    ScChannelId    channel,
    uint16_t       opcode,
    const uint8_t* data,
    uint32_t       len,
    uint32_t       flags);

typedef void (SC_CDECL *ScSyncKvFn)(
    void*          user,
    const char*    key,
    const uint8_t* data,
    uint32_t       len,
    uint32_t       seq);

/* =========================================================================
 * 4. Domain 4: Entity, LiveRef, Ext-State & Limit Guards
 * ========================================================================= */

typedef enum ScLimitKind {
    SC_LIMIT_CITIES              = 0, /* Civ planet city cap (vanilla 10) */
    SC_LIMIT_COLONIES            = 1, /* Space colonies per planet (vanilla 3) */
    SC_LIMIT_NESTS               = 2, /* Creature active wild nests (vanilla 16) */
    SC_LIMIT_PACK_SIZE           = 3, /* Creature pack members (vanilla 3) */
    SC_LIMIT_TRIBE_POP           = 4, /* Tribe member population cap (vanilla 12) */
    SC_LIMIT_GA_PROPS            = 5, /* GA adventure placed prop cap (vanilla 512) */
    SC_LIMIT_GA_TEXT_BYTES       = 6, /* GA adventure string byte ceiling (vanilla 192) */
    SC_LIMIT_PLANET_RADIUS_SCALE = 7, /* Fixed-point percent: 100 = 1.0x, 800 = 8.0x */
    SC_LIMIT_CUSTOM_SPICES       = 8, /* Distinct Space spice/trade resource count (vanilla 6) */
    SC_LIMIT_COUNT
} ScLimitKind;

typedef void (SC_CDECL *ScExtStateFn)(
    void*          user,
    uint32_t       net_id,
    const char*    key,
    const uint8_t* data,
    uint32_t       len);

/* =========================================================================
 * 5. Domain 5: Typed Stage & Subsystem Hook Registration & Event Payloads
 * ========================================================================= */

typedef enum ScHookResult {
    SC_HOOK_CONTINUE = 0, /* Pass unchanged to next listener and original handler */
    SC_HOOK_MODIFIED = 1, /* Listener mutated event fields; continue chain */
    SC_HOOK_BLOCK    = 2  /* Stop chain and cancel original action where permitted */
} ScHookResult;

typedef enum ScHookId {
    SC_HOOK_NONE = 0,

    /* Lifecycle (1..12) */
    SC_HOOK_SESSION_START = 1,
    SC_HOOK_SESSION_END   = 2,
    SC_HOOK_WORLD_ENTER   = 3,
    SC_HOOK_WORLD_CHANGE  = 4,
    SC_HOOK_STAGE_CHANGE  = 5,
    SC_HOOK_PLAYER_JOIN   = 6,
    SC_HOOK_PLAYER_LEAVE  = 7,
    SC_HOOK_TICK          = 8,
    SC_HOOK_WORLD_TICK    = 9,
    SC_HOOK_OVERLAY       = 10,
    SC_HOOK_SAVE_BEFORE   = 11,
    SC_HOOK_SAVE_AFTER    = 12,

    /* Cell Stage (13..16) */
    SC_HOOK_CELL_STEP        = 13,
    SC_HOOK_CELL_MODEL_KEY   = 14,
    SC_HOOK_CELL_DAMAGE      = 15,
    SC_HOOK_CELL_PART_UNLOCK = 16,

    /* Creature Stage (17..23) */
    SC_HOOK_CREATURE_DAMAGE        = 17,
    SC_HOOK_CREATURE_DNA_GAIN      = 18,
    SC_HOOK_CREATURE_ABILITY_USE   = 19,
    SC_HOOK_CREATURE_SOCIAL_RESULT = 20,
    SC_HOOK_CREATURE_PART_UNLOCK   = 21,
    SC_HOOK_CREATURE_KO_REVIVE     = 22,
    SC_HOOK_NPC_LIFECYCLE          = 23,

    /* Tribe Stage (24..28) */
    SC_HOOK_TRIBE_COMMAND    = 24,
    SC_HOOK_TRIBE_BUILDING   = 25,
    SC_HOOK_TRIBE_STANCE     = 26,
    SC_HOOK_TRIBE_FOOD_DELTA = 27,
    SC_HOOK_TRIBE_GRADUATE   = 28,

    /* Civilization Stage (29..33) */
    SC_HOOK_CIV_CITY_EVENT    = 29,
    SC_HOOK_CIV_SUPERWEAPON   = 30,
    SC_HOOK_CIV_WALLET_DELTA  = 31,
    SC_HOOK_CIV_DESIGN        = 32,
    SC_HOOK_CIV_VEHICLE_SPAWN = 33,

    /* Space Stage (34..40) */
    SC_HOOK_SPACE_STAR_ENTER = 34,
    SC_HOOK_SPACE_TOOL_USE   = 35,
    SC_HOOK_SPACE_TERRAFORM  = 36,
    SC_HOOK_SPACE_COLONY     = 37,
    SC_HOOK_SPACE_DIPLOMACY  = 38,
    SC_HOOK_SPACE_TRADE      = 39,
    SC_HOOK_SPACE_BADGE      = 40,

    /* Galactic Adventures (41..46) */
    SC_HOOK_ADV_ACT_CHANGE = 41,
    SC_HOOK_ADV_STATE      = 42,
    SC_HOOK_ADV_GOAL       = 43,
    SC_HOOK_ADV_CHECKPOINT = 44,
    SC_HOOK_ADV_REWARD     = 45,
    SC_HOOK_ADV_EDITOR_OP  = 46,

    /* Editors, Creations & Parts (47..52) */
    SC_HOOK_EDITOR_ENTER       = 47,
    SC_HOOK_EDITOR_EXIT        = 48,
    SC_HOOK_CREATION_BAKE      = 49,
    SC_HOOK_CREATION_SERIALIZE = 50,
    SC_HOOK_PART_SUBSTITUTE    = 51,
    SC_HOOK_VALIDATION_POLICY  = 52,

    /* Combat, Economy, Diplomacy, Social & System (53..61) */
    SC_HOOK_DAMAGE_GENERIC    = 53,
    SC_HOOK_RESOURCE_REGISTER = 54,
    SC_HOOK_TRANSACTION       = 55,
    SC_HOOK_DIPLOMACY_DELTA   = 56,
    SC_HOOK_STAGE_VOTE        = 57,
    SC_HOOK_CHEAT_COMMAND     = 58,
    SC_HOOK_CHAT_MESSAGE      = 59,
    SC_HOOK_SAVE_STRIP_OBJ    = 60,
    SC_HOOK_SAVE_STRIP_KEY    = 61,

    /* SDK v1.1 Total-Conversion Hooks (62..65) */
    SC_HOOK_CREATURE_ACTION   = 62,
    SC_HOOK_PLAY_ANIMATION    = 63,
    SC_HOOK_PUPPET_POSE       = 64,
    SC_HOOK_D3D_RESET         = 65,

    SC_HOOK_COUNT
} ScHookId;

typedef ScHookResult (SC_CDECL *ScHookFn)(void* user, ScHookId hook_id, void* event_data);

/* ---- Lifecycle Event Payloads ---- */

typedef struct ScEvSessionStart {
    uint32_t struct_size;
    uint32_t role;           /* ScSessionRole */
    uint32_t local_peer_id;
    uint32_t peer_count;
    uint8_t  is_rivals;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvSessionStart;

typedef struct ScEvSessionEnd {
    uint32_t struct_size;
    uint32_t reason; /* 0=leave, 1=disconnect, 2=kicked, 3=unload, 4=shutdown */
} ScEvSessionEnd;

typedef struct ScEvWorldEnter {
    uint32_t    struct_size;
    uint32_t    world_id;
    uint32_t    stage;       /* ScStageId */
    uint8_t     is_host;
    uint8_t     is_resumed;
    uint8_t     _pad[2];
    const char* world_name;  /* Borrowed UTF-8 pointer */
} ScEvWorldEnter;

typedef struct ScEvWorldChange {
    uint32_t    struct_size;
    uint32_t    prev_world_id;
    uint32_t    new_world_id;
    uint32_t    _pad0;
    const char* new_world_name; /* Borrowed UTF-8 pointer */
} ScEvWorldChange;

typedef struct ScEvStageChange {
    uint32_t struct_size;
    uint32_t prev_stage;    /* ScStageId */
    uint32_t new_stage;     /* ScStageId */
    uint32_t prev_raw_mode;
    uint32_t new_raw_mode;
    uint32_t _pad0;
} ScEvStageChange;

typedef struct ScEvPlayerJoin {
    uint32_t    struct_size;
    uint32_t    peer_id;
    uint8_t     is_host;
    uint8_t     has_mod_cap;
    uint8_t     _pad[2];
    uint32_t    _pad1;
    const char* player_name; /* Borrowed UTF-8 pointer */
    const char* player_key;  /* Borrowed UTF-8 pointer */
} ScEvPlayerJoin;

typedef struct ScEvPlayerLeave {
    uint32_t    struct_size;
    uint32_t    peer_id;
    uint32_t    reason;      /* 0=left, 1=timeout, 2=kicked, 3=mismatch */
    uint32_t    _pad0;
    const char* player_key;  /* Borrowed UTF-8 pointer */
} ScEvPlayerLeave;

typedef struct ScEvTick {
    uint32_t struct_size;
    uint32_t stage;       /* ScStageId */
    double   now_seconds; /* Monotonic time in seconds */
    float    dt_seconds;  /* Frame delta seconds */
    uint8_t  is_host;
    uint8_t  in_session;
    uint8_t  _pad[2];
    uint64_t frame_index;
} ScEvTick;

typedef struct ScEvWorldTick {
    uint32_t struct_size;
    uint32_t stage;       /* ScStageId */
    double   now_seconds;
    float    dt_seconds;
    uint32_t world_id;
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvWorldTick;

typedef struct ScEvOverlay {
    uint32_t struct_size;
    uint32_t stage;       /* ScStageId */
    int32_t  screen_w;
    int32_t  screen_h;
    void*    d3d9_device; /* IDirect3DDevice9* (read-only; prefer api->ui_overlay_*) */
} ScEvOverlay;

typedef struct ScEvSaveBefore {
    uint32_t    struct_size;
    uint32_t    world_id;
    uint8_t     is_autosave;
    uint8_t     is_host;
    uint8_t     _pad[2];
    uint32_t    _pad1;
    const char* world_name; /* Borrowed UTF-8 pointer */
} ScEvSaveBefore;

typedef struct ScEvSaveAfter {
    uint32_t    struct_size;
    uint32_t    world_id;
    uint8_t     wrote_ok;
    uint8_t     is_autosave;
    uint8_t     _pad[2];
    uint32_t    _pad1;
    const char* world_name; /* Borrowed UTF-8 pointer */
} ScEvSaveAfter;

/* ---- Cell Stage Event Payloads ---- */

typedef struct ScEvCellStep {
    uint32_t struct_size;
    uint32_t cell_count;
    float    dt_seconds;
    uint8_t  is_host;
    uint8_t  held;
    uint8_t  _pad[2];
} ScEvCellStep;

typedef struct ScEvCellModelKey {
    uint32_t      struct_size;
    uint32_t      flags;     /* Bit 0: is_player_cell */
    ScResourceKey model_key; /* Mutable: set and return SC_HOOK_MODIFIED to override */
    uint32_t      _pad0;
    void*         cell_res;  /* Opaque engine resource pointer (valid during call only) */
} ScEvCellModelKey;

typedef struct ScEvCellDamage {
    uint32_t struct_size;
    uint32_t attacker_cell_idx;
    uint32_t victim_cell_idx;
    uint32_t damage_type; /* 0=bite, 1=spike, 2=electric, 3=poison, 4=other */
    float    damage;      /* Mutable */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvCellDamage;

typedef struct ScEvCellPartUnlock {
    uint32_t      struct_size;
    uint32_t      peer_id;
    ScResourceKey part_key;
    uint32_t      _pad0;
} ScEvCellPartUnlock;

/* ---- Creature Stage Event Payloads ---- */

typedef struct ScEvCreatureDamage {
    uint32_t       struct_size;
    uint32_t       damage_type;
    float          damage;       /* Mutable */
    uint32_t       attacker_net_id;
    uint32_t       victim_net_id;
    uint8_t        is_host;
    uint8_t        victim_is_player;
    uint8_t        _pad[2];
    ScEntityHandle attacker;
    ScEntityHandle victim;
} ScEvCreatureDamage;

typedef struct ScEvCreatureDnaGain {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t cause;  /* 0=other, 1=kill, 2=ally, 3=nest, 4=bone, 5=quest */
    float    amount; /* Mutable */
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvCreatureDnaGain;

typedef struct ScEvCreatureAbilityUse {
    uint32_t       struct_size;
    uint32_t       ability_id;
    uint32_t       ability_level;
    uint32_t       actor_net_id;
    uint32_t       target_net_id;
    float          cooldown_sec; /* Read-only / advisory (Spore computes cooldown in cCreatureAbility) */
    float          energy_cost;  /* Read-only / advisory (Spore computes energy in cCreatureAbility) */
    uint8_t        is_host;
    uint8_t        _pad[3];
    ScEntityHandle actor;
    ScEntityHandle target;
} ScEvCreatureAbilityUse;

typedef struct ScEvCreatureSocialResult {
    uint32_t      struct_size;
    uint32_t      peer_id;
    uint32_t      npc_net_id;
    uint32_t      outcome;      /* 0=fail, 1=impress_step, 2=allied, 3=extinct */
    uint32_t      reaction_anim;
    float         dna_reward;   /* Mutable */
    ScResourceKey species_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
} ScEvCreatureSocialResult;

typedef struct ScEvCreaturePartUnlock {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t part_lo;
    uint32_t part_hi;
    uint32_t source; /* 0=bone_pile, 1=alpha, 2=sync, 3=mod */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvCreaturePartUnlock;

typedef struct ScEvCreatureKoRevive {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t reviver_peer_id;
    uint32_t state;            /* 0=up, 1=knocked_out, 2=revived, 3=respawned */
    float    downed_timer_sec; /* Mutable when state == 1 */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvCreatureKoRevive;

typedef struct ScEvNpcLifecycle {
    uint32_t       struct_size;
    uint32_t       action; /* 0=spawn, 1=death, 2=despawn, 3=pickup, 4=drop */
    uint32_t       npc_net_id;
    uint32_t       herd_id;
    ScResourceKey  species_key;
    ScVec3         pos;
    uint8_t        is_epic;
    uint8_t        is_rogue;
    uint8_t        is_alpha;
    uint8_t        is_host;
    uint32_t       _pad0;
    ScEntityHandle npc;
} ScEvNpcLifecycle;

/* ---- Tribe Stage Event Payloads ---- */

typedef struct ScEvTribeCommand {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t command_kind;
    uint32_t tribe_id;
    uint32_t target_net_id;
    ScVec3   target_pos;
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvTribeCommand;

typedef struct ScEvTribeBuilding {
    uint32_t       struct_size;
    uint32_t       action;        /* 0=place, 1=destroy, 2=upgrade */
    uint32_t       tribe_id;
    uint32_t       building_type;
    ScVec3         pos;
    uint8_t        is_host;
    uint8_t        _pad[3];
    ScEntityHandle building;
} ScEvTribeBuilding;

typedef struct ScEvTribeStance {
    uint32_t struct_size;
    uint32_t tribe_id;
    uint32_t other_tribe_id;
    int32_t  old_stance;
    int32_t  new_stance; /* Mutable */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvTribeStance;

typedef struct ScEvTribeFoodDelta {
    uint32_t struct_size;
    uint32_t tribe_id;
    uint32_t peer_id;
    int32_t  delta; /* Mutable */
    int32_t  new_total;
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvTribeFoodDelta;

typedef struct ScEvTribeGraduate {
    uint32_t struct_size;
    uint32_t tribe_id;
    uint32_t outcome_card; /* 0=aggressive, 1=industrious, 2=friendly */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvTribeGraduate;

/* ---- Civilization Stage Event Payloads ---- */

typedef struct ScEvCivCityEvent {
    uint32_t       struct_size;
    uint32_t       action;         /* 0=capture, 1=buy, 2=convert, 3=founded, 4=building */
    uint32_t       city_index;
    uint32_t       old_owner_id;
    uint32_t       new_owner_id;
    uint32_t       specialty;      /* 0=none, 1=military, 2=economic, 3=religious */
    uint8_t        is_host;
    uint8_t        _pad[3];
    uint32_t       _pad1;
    ScEntityHandle city;
} ScEvCivCityEvent;

typedef struct ScEvCivSuperweapon {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t weapon_type;
    uint32_t target_city_index;
    ScVec3   target_pos;
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvCivSuperweapon;

typedef struct ScEvCivWalletDelta {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t nation_id;
    int32_t  delta; /* Mutable */
    int32_t  new_balance;
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvCivWalletDelta;

typedef struct ScEvCivDesign {
    uint32_t      struct_size;
    uint32_t      peer_id;
    uint32_t      slot_kind; /* 0=city_hall, 1=house, 2=factory, 3=entertainment, 4=turret, 5=land, 6=sea, 7=air */
    ScResourceKey design_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
} ScEvCivDesign;

typedef struct ScEvCivVehicleSpawn {
    uint32_t       struct_size;
    uint32_t       city_index;
    uint32_t       owner_id;
    uint32_t       vehicle_kind; /* 0=land, 1=sea, 2=air, 3=harvester */
    ScVec3         pos;
    uint8_t        allow_out_of_bounds; /* Mutable: set 1 to bypass local Civ AI/rivals spawn gate (mods like Civ-Insanity) */
    uint8_t        is_host;
    uint8_t        _pad[2];
    ScEntityHandle vehicle;
} ScEvCivVehicleSpawn;

/* ---- Space Stage Event Payloads ---- */

typedef struct ScEvSpaceStarEnter {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t star_id;
    uint32_t planet_id;
    uint32_t planet_count;
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvSpaceStarEnter;

typedef struct ScEvSpaceToolUse {
    uint32_t      struct_size;
    uint32_t      peer_id;
    uint32_t      star_id;
    uint32_t      planet_id;
    ScResourceKey tool_key;
    ScVec3        target_pos;
    float         energy_cost;   /* Read-only / advisory (Spore computes energy in cToolStrategy) */
    float         cooldown_sec;  /* Read-only / advisory (Spore computes cooldown in cToolStrategy) */
    int32_t       ammo_consumed; /* Read-only / advisory (Spore consumes ammo in cToolStrategy) */
    uint8_t       is_host;
    uint8_t       _pad[3];
} ScEvSpaceToolUse;

typedef struct ScEvSpaceTerraform {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t star_id;
    uint32_t planet_id;
    float    temp_delta;  /* Mutable on temperature changes (0 when atmo/water delta) */
    float    atmo_delta;  /* Mutable on atmosphere changes (0 when temp/water delta; water is blockable via SC_HOOK_BLOCK) */
    int32_t  old_tscore;
    int32_t  new_tscore;
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvSpaceTerraform;

typedef struct ScEvSpaceColony {
    uint32_t struct_size;
    uint32_t action; /* 0=place, 1=destroy, 2=capture, 3=building */
    uint32_t peer_id;
    uint32_t star_id;
    uint32_t planet_id;
    uint32_t empire_id;
    uint32_t colony_count;
    ScVec3   pos;
    uint8_t  allow_t0_colony; /* Advisory: set 1 on SC_HOOK_MODIFIED for colony mods; blockable via SC_HOOK_BLOCK */
    uint8_t  is_host;
    uint8_t  _pad[2];
    uint32_t _pad1;
} ScEvSpaceColony;

typedef struct ScEvSpaceDiplomacy {
    uint32_t struct_size;
    uint32_t empire_a_id;
    uint32_t empire_b_id;
    uint32_t reason_code;
    float    relation_delta; /* Mutable */
    float    new_relation;
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvSpaceDiplomacy;

typedef struct ScEvSpaceTrade {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t empire_id;
    uint32_t resource_id; /* Spice/trade-good 32-bit resource instance ID */
    int32_t  quantity;    /* Positive = buy, negative = sell */
    int32_t  unit_price;  /* Mutable */
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvSpaceTrade;

typedef struct ScEvSpaceBadge {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t badge_id;
    uint32_t badge_level;
    uint32_t archetype_id;
    uint8_t  is_joker_lock; /* Mutable: set 0 to suppress Joker Badge lock */
    uint8_t  is_host;
    uint8_t  _pad[2];
} ScEvSpaceBadge;

/* ---- Galactic Adventures (GA) Event Payloads ---- */

typedef struct ScEvAdvActChange {
    uint32_t      struct_size;
    uint32_t      prev_act;
    uint32_t      new_act;
    ScResourceKey adventure_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
    uint32_t      _pad1;
} ScEvAdvActChange;

typedef struct ScEvAdvState {
    uint32_t      struct_size;
    uint32_t      old_state;
    uint32_t      new_state; /* 0=intro, 1=playing, 2=won, 3=lost, 4=editing */
    ScResourceKey adventure_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
    uint32_t      _pad1;
} ScEvAdvState;

typedef struct ScEvAdvGoal {
    uint32_t struct_size;
    uint32_t peer_id;
    uint32_t act_index;
    uint32_t goal_index;
    uint32_t progress;   /* Mutable */
    uint32_t required;
    uint8_t  completed;  /* Mutable */
    uint8_t  is_host;
    uint8_t  _pad[2];
} ScEvAdvGoal;

typedef struct ScEvAdvCheckpoint {
    uint32_t      struct_size;
    uint32_t      action;     /* 0=save_checkpoint, 1=restore_checkpoint */
    uint32_t      act_index;  /* Mutable on restore */
    ScResourceKey adventure_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
    uint32_t      _pad1;
} ScEvAdvCheckpoint;

typedef struct ScEvAdvReward {
    uint32_t      struct_size;
    uint32_t      peer_id;
    int32_t       captain_points; /* Read-only / advisory (observed at adventure win; engine awards points internally) */
    ScResourceKey adventure_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
    uint32_t      _pad1;
} ScEvAdvReward;

typedef struct ScEvAdvEditorOp {
    uint32_t      struct_size;
    uint32_t      peer_id;
    uint32_t      op_kind;    /* 0=place, 1=move, 2=scale, 3=delete, 4=text, 5=act */
    uint32_t      prop_count;
    float         scale;      /* Mutable */
    uint32_t      text_bytes;
    ScResourceKey asset_key;
    uint8_t       is_host;
    uint8_t       _pad[3];
} ScEvAdvEditorOp;

/* ---- Editors, Creations & Parts Event Payloads ---- */

typedef struct ScEvEditorEnter {
    uint32_t struct_size;
    uint32_t editor_id; /* Spore editor ID (Creature, Cell, Vehicle, Building, UFO, Captain, Adv) */
    uint32_t stage;     /* ScStageId */
    uint8_t  is_host;
    uint8_t  _pad[3];
} ScEvEditorEnter;

typedef struct ScEvEditorExit {
    uint32_t      struct_size;
    uint32_t      editor_id;
    uint8_t       saved;
    uint8_t       _pad[3];
    ScResourceKey creation_key;
} ScEvEditorExit;

typedef struct ScEvCreationBake {
    uint32_t      struct_size;
    uint32_t      peer_id;
    ScResourceKey creation_key;
    uint32_t      part_count;
    uint32_t      payload_bytes;
    uint8_t       is_remote_puppet;
    uint8_t       _pad[3];
} ScEvCreationBake;

typedef struct ScEvCreationSerialize {
    uint32_t       struct_size;
    uint32_t       direction;     /* 0=outbound_pack, 1=inbound_unpack */
    uint32_t       peer_id;
    uint32_t       data_len;
    ScResourceKey  creation_key;
    uint32_t       flags;         /* Bit 0: has_acp_paint, Bit 1: has_unbounded_scale, Bit 2: force_saved */
    const uint8_t* data;          /* Borrowed payload buffer */
} ScEvCreationSerialize;

typedef struct ScEvPartSubstitute {
    uint32_t      struct_size;
    uint32_t      peer_id;
    ScResourceKey missing_part;     /* Missing custom rigblock key */
    ScResourceKey replacement_part; /* Mutable: set and return SC_HOOK_MODIFIED */
    uint32_t      hint_flags;       /* ScPartHintFlags */
    uint8_t       omit_part;        /* Mutable: set 1 to safely omit cosmetic/effect part */
    uint8_t       _pad[3];
} ScEvPartSubstitute;

typedef struct ScEvValidationPolicy {
    uint32_t      struct_size;
    uint32_t      peer_id;
    uint32_t      check_kind; /* 0=force_save, 1=complexity, 2=scale_bounds, 3=bone_graph */
    uint32_t      metric_value;
    ScResourceKey creation_key;
    uint8_t       allow;      /* Mutable: 0=reject/fallback, 1=allow */
    uint8_t       _pad[3];
} ScEvValidationPolicy;

/* ---- Combat, Economy, Diplomacy, Social & System Event Payloads ---- */

typedef struct ScEvDamageGeneric {
    uint32_t       struct_size;
    uint32_t       stage; /* ScStageId */
    uint32_t       damage_type;
    float          damage; /* Mutable */
    uint32_t       attacker_net_id;
    uint32_t       victim_net_id;
    uint8_t        is_host;
    uint8_t        _pad[3];
    uint32_t       _pad1;
    ScEntityHandle attacker;
    ScEntityHandle victim;
} ScEvDamageGeneric;

typedef struct ScEvResourceRegister {
    uint32_t      struct_size;
    uint32_t      resource_id;    /* 32-bit spice/resource ID */
    uint32_t      category;       /* 0=spice, 1=mineral, 2=trade_good, 3=currency */
    int32_t       base_value;     /* Mutable */
    int32_t       max_stack;      /* Read-only (vanilla cargo hold stack size 99) */
    ScResourceKey icon_key;
    const char*   name;           /* Borrowed UTF-8 name */
} ScEvResourceRegister;

typedef struct ScEvTransaction {
    uint32_t struct_size;
    uint32_t stage;       /* ScStageId */
    uint32_t peer_id;
    uint32_t currency_id; /* 0=dna, 1=food, 2=sporebucks, >=16=custom resource_id */
    int64_t  delta;       /* Mutable */
    int64_t  new_balance;
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvTransaction;

typedef struct ScEvDiplomacyDelta {
    uint32_t struct_size;
    uint32_t stage;       /* ScStageId */
    uint32_t faction_a_id;
    uint32_t faction_b_id;
    float    delta;       /* Mutable */
    float    new_value;
    uint8_t  is_host;
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScEvDiplomacyDelta;

typedef struct ScEvStageVote {
    uint32_t    struct_size;
    uint32_t    vote_round;
    uint32_t    vote_flags;
    uint32_t    target_editor;
    uint8_t     active;
    uint8_t     seconds_left;
    uint8_t     is_host;
    uint8_t     _pad;
    uint32_t    _pad1;
    const char* label; /* Borrowed UTF-8 text */
} ScEvStageVote;

typedef struct ScEvCheatCommand {
    uint32_t    struct_size;
    uint32_t    peer_id;
    uint8_t     is_host;
    uint8_t     is_remote;
    uint8_t     _pad[2];
    uint32_t    _pad1;
    const char* command; /* Borrowed UTF-8 command keyword */
    const char* args;    /* Borrowed UTF-8 argument tail */
} ScEvCheatCommand;

typedef struct ScEvChatMessage {
    uint32_t    struct_size;
    uint32_t    sender_peer_id;
    uint8_t     is_system;
    uint8_t     is_local;
    uint8_t     _pad[2];
    uint32_t    _pad1;
    const char* sender_name; /* Borrowed UTF-8 pointer */
    const char* text;        /* Borrowed UTF-8 pointer */
} ScEvChatMessage;

typedef struct ScEvSaveStripObj {
    uint32_t       struct_size;
    uint32_t       noun;
    uint8_t        strip; /* Mutable: set 1 (or return SC_HOOK_BLOCK) to write null ref */
    uint8_t        _pad[3];
    uint32_t       _pad1;
    ScEntityHandle entity;
} ScEvSaveStripObj;

typedef struct ScEvSaveStripKey {
    uint32_t      struct_size;
    uint32_t      _pad0;
    ScResourceKey key;      /* Mutable: rewrite key and return SC_HOOK_MODIFIED */
    uint8_t       rewritten;
    uint8_t       _pad[3];
} ScEvSaveStripKey;

/* ---- SDK v1.1 Total-Conversion Event Payloads ---- */

/* Wraps App::cCreatureModeStrategy::ExecuteAction; supports SC_HOOK_BLOCK. */
typedef struct ScEvCreatureAction {
    uint32_t       struct_size;
    uint32_t       action_id;
    uint32_t       game_mode;
    uint8_t        is_host;
    uint8_t        _pad[3];
    ScEntityHandle actor;
    uintptr_t      data_ptr;
} ScEvCreatureAction;

/* Wraps Anim::AnimatedCreature::PlayAnimation; supports SC_HOOK_MODIFIED & SC_HOOK_BLOCK. */
typedef struct ScEvPlayAnimation {
    uint32_t       struct_size;
    uint32_t       net_id;
    uint32_t       anim_id;   /* Mutable */
    uint8_t        loop;      /* Mutable: 0 or 1 */
    uint8_t        is_local;  /* 0 or 1 */
    uint8_t        is_puppet; /* 0 or 1 */
    uint8_t        is_host;   /* 0 or 1 */
    ScEntityHandle creature;
} ScEvPlayAnimation;

/* Fires in puppets.cpp right before driving a remote partner's puppet. */
typedef struct ScEvPuppetPose {
    uint32_t       struct_size;
    uint32_t       peer_id;
    ScEntityHandle puppet;
    float          pos[3];            /* Mutable */
    float          quat[4];           /* Mutable */
    float          scale;             /* Mutable */
    uint32_t       anim_id;           /* Mutable */
    uint32_t       custom_flags;      /* Read-only from peer ext state */
    float          ext_f[3];          /* Read-only from peer ext state */
    uint8_t        override_pos;      /* Mutable: set 1 to apply mutated pos */
    uint8_t        override_quat;     /* Mutable: set 1 to apply mutated quat */
    uint8_t        override_anim;     /* Mutable: set 1 to apply mutated anim_id */
    uint8_t        skip_ground_clamp; /* Mutable: set 1 to skip terrain clamp (flight/dive) */
} ScEvPuppetPose;

/* Notifies graphics/shader mods cleanly on D3D9 device lost/reset. */
typedef struct ScEvD3dReset {
    uint32_t  struct_size;
    uint32_t  width;
    uint32_t  height;
    uint8_t   phase;   /* 0=before_reset, 1=after_reset */
    uint8_t   _pad[3];
    uintptr_t device;  /* IDirect3DDevice9* */
} ScEvD3dReset;

/* =========================================================================
 * 6 & 7. Domain 7: DBPF, PropertyList & Part Fallback Types
 * ========================================================================= */

typedef enum ScPackageSource {
    SC_PKG_SRC_STOCK    = 0,
    SC_PKG_SRC_DATA     = 1,
    SC_PKG_SRC_DATA_EP1 = 2,
    SC_PKG_SRC_MANAGED  = 3,
    SC_PKG_SRC_MODAPI   = 4,
    SC_PKG_SRC_APPDATA  = 5
} ScPackageSource;

typedef struct ScPackageInfo {
    uint32_t struct_size;     /* Caller initializes to sizeof(ScPackageInfo) */
    uint32_t source;          /* ScPackageSource */
    uint32_t tier;            /* ScModTier */
    uint32_t record_count;
    uint64_t file_size_bytes;
    uint64_t gameplay_hash64;
    uint64_t asset_hash64;
    uint8_t  is_stock;
    uint8_t  enabled;
    uint8_t  _pad[6];
    char     filename[128];   /* Basename (UTF-8) */
} ScPackageInfo;

typedef enum ScPartHintFlags {
    SC_PART_HINT_NONE            = 0u,
    SC_PART_HINT_INVISIBLE       = 1u << 0, /* Invisible connector / utility part */
    SC_PART_HINT_EFFECT          = 1u << 1, /* Particle / decal / floating effect */
    SC_PART_HINT_CUSTOM_SHADER   = 1u << 2, /* Fur / metallic / custom material */
    SC_PART_HINT_ABILITY_BEARING = 1u << 3, /* Grants combat/social/movement abilities */
    SC_PART_HINT_OMIT_ON_FALLBACK = 1u << 4 /* Safer to omit than substitute a clunky horn */
} ScPartHintFlags;

typedef struct ScPartFallbackHint {
    uint32_t      struct_size;  /* sizeof(ScPartFallbackHint) */
    uint32_t      flags;        /* Bitmask of ScPartHintFlags */
    ScResourceKey part_key;     /* Custom rigblock key (type/group may be 0 for wildcard) */
    ScResourceKey fallback_key; /* Preferred vanilla fallback key (all-zero if omit/auto) */
    uint32_t      role_mask;    /* Optional capability/role bitmask */
    uint32_t      _pad0;
} ScPartFallbackHint;

/* =========================================================================
 * 8. Domain 8: UI, HUD, Options, Overlay, Hotkeys & i18n
 * ========================================================================= */

typedef enum ScNotifyKind {
    SC_NOTIFY_INFO    = 0,
    SC_NOTIFY_SUCCESS = 1,
    SC_NOTIFY_WARN    = 2,
    SC_NOTIFY_ERROR   = 3,
    SC_NOTIFY_MOD     = 4
} ScNotifyKind;

typedef enum ScOptionKind {
    SC_OPT_TOGGLE    = 0,
    SC_OPT_CHOICE    = 1,
    SC_OPT_INT_RANGE = 2
} ScOptionKind;

typedef enum ScKeyModMask {
    SC_KEYMOD_NONE  = 0u,
    SC_KEYMOD_SHIFT = 1u << 0,
    SC_KEYMOD_CTRL  = 1u << 1,
    SC_KEYMOD_ALT   = 1u << 2
} ScKeyModMask;

typedef struct ScModOptionDef {
    uint32_t           struct_size;   /* sizeof(ScModOptionDef) */
    uint32_t           kind;          /* ScOptionKind */
    const char*        key;           /* Unique key within mod: ^[a-z0-9][a-z0-9._-]{0,47}$ */
    const char*        label;         /* Display label (UTF-8) */
    const char*        tooltip;       /* Optional hover description (UTF-8) */
    int32_t            default_val;
    int32_t            min_val;       /* Used for SC_OPT_INT_RANGE */
    int32_t            max_val;       /* Used for SC_OPT_INT_RANGE */
    uint32_t           choice_count;  /* Used for SC_OPT_CHOICE */
    const char* const* choice_labels; /* Parallel UTF-8 choice labels */
    uint8_t            host_synced;   /* 1 = host-authoritative session option */
    uint8_t            _pad[3];
    uint32_t           _pad1;
} ScModOptionDef;

typedef void (SC_CDECL *ScOptionChangedFn)(void* user, const char* key, int32_t new_val);
typedef void (SC_CDECL *ScHotkeyFn)(void* user, const char* action_id);

/* =========================================================================
 * 9. Domain 9: Diagnostics & Memory Health
 * ========================================================================= */

typedef enum ScLogLevel {
    SC_LOG_DEBUG = 0,
    SC_LOG_INFO  = 1,
    SC_LOG_WARN  = 2,
    SC_LOG_ERROR = 3
} ScLogLevel;

typedef enum ScMemSeverity {
    SC_MEM_OK       = 0,
    SC_MEM_WARN     = 1, /* < 350 MB free or > 80% used */
    SC_MEM_CRITICAL = 2  /* < 180 MB free or < 64 MB largest contiguous block */
} ScMemSeverity;

typedef struct ScMemoryStatus {
    uint32_t struct_size;           /* Caller initializes to sizeof(ScMemoryStatus) */
    uint32_t total_va_mb;           /* ~2048 without LAA, ~4096 with 4GB/LAA patch */
    uint32_t used_va_mb;
    uint32_t free_va_mb;
    uint32_t largest_free_block_mb;
    uint32_t severity;              /* ScMemSeverity */
    uint8_t  laa_enabled;           /* 1 if SporeApp.exe has IMAGE_FILE_LARGE_ADDRESS_AWARE */
    uint8_t  _pad[3];
    uint32_t _pad1;
} ScMemoryStatus;

typedef const char* (SC_CDECL *ScDiagContextFn)(void* user);

/* =========================================================================
 * 9b. SDK v1.1 Subsystems: Blobs, Puppet Ext, World Objects & Creation Sidecars
 * ========================================================================= */

/* Content-addressed binary blobs (up to SC_BLOB_MAX_BYTES = 8 MiB). */
typedef enum ScBlobStatus {
    SC_BLOB_OK        = 0,
    SC_BLOB_PROGRESS  = 1,
    SC_BLOB_NOT_FOUND = 2,
    SC_BLOB_ERROR     = 3,
    SC_BLOB_TOO_LARGE = 4
} ScBlobStatus;

typedef void (SC_CDECL *ScBlobCallbackFn)(
    void*          user,
    uint64_t       blob_hash64,
    int32_t        status,
    uint32_t       received_bytes,
    uint32_t       total_bytes,
    const uint8_t* data);

/* Puppet extended state piggybacked on the 20 Hz pose stream. */
typedef struct ScPuppetExtState {
    uint32_t struct_size;  /* Caller initializes to sizeof(ScPuppetExtState) */
    uint32_t peer_id;
    uint32_t custom_flags;
    uint32_t seq;
    float    ext_f[3];
    uint8_t  valid;        /* 0 or 1 */
    uint8_t  _pad[3];
} ScPuppetExtState;

/* Replicated custom world objects (Build mode props, Space fauna, dropped food). */
typedef enum ScWorldObjEvent {
    SC_WOBJ_SPAWN        = 1,
    SC_WOBJ_UPDATE       = 2,
    SC_WOBJ_REMOVE       = 3,
    SC_WOBJ_SNAPSHOT_END = 4
} ScWorldObjEvent;

typedef struct ScWorldObjectState {
    uint32_t struct_size;    /* Caller initializes to sizeof(ScWorldObjectState) */
    uint32_t mod_id_hash;
    uint64_t obj_id;         /* 8-byte aligned unique object ID within mod */
    uint32_t type_id;
    uint32_t model_instance;
    uint32_t model_group;
    uint32_t owner_peer;
    uint32_t flags;
    float    pos[3];
    float    quat[4];
    float    scale;
    uint32_t planet_id;
    uint32_t stage_mode;
    uint32_t custom_len;
} ScWorldObjectState;

typedef void (SC_CDECL *ScWorldObjCallbackFn)(
    void*                     user,
    uint32_t                  event_kind,
    const ScWorldObjectState* state,
    const uint8_t*            custom_data,
    uint32_t                  custom_len);

/* Per-creation sidecar metadata (traits + content-addressed paint DDS blob hash). */
typedef struct ScCreationSidecarInfo {
    uint32_t      struct_size;  /* Caller initializes to sizeof(ScCreationSidecarInfo) */
    uint32_t      mod_id_hash;
    ScResourceKey creation_key;
    uint32_t      _pad0;
    uint64_t      blob_hash64;  /* Optional linked content-addressed blob (0 if none) */
    uint32_t      owner_peer;
    uint32_t      meta_len;
} ScCreationSidecarInfo;

typedef void (SC_CDECL *ScCreationSidecarCallbackFn)(
    void*                        user,
    const ScCreationSidecarInfo* info,
    const uint8_t*               meta_bytes,
    uint32_t                     meta_len);

/* =========================================================================
 * 10. Master API Function Table (Append-Only)
 * ========================================================================= */

typedef struct ScModApi {
    uint32_t abi_version; /* SC_MOD_ABI_VERSION (1) */
    uint32_t struct_size; /* sizeof(ScModApi) for forward compatibility */

    /* ---- 1. Manifest, Registration, Claims & Query ---- */
    int32_t  (SC_CDECL *register_mod)(const ScModInfo* info, const ScModDescriptor* desc, ScModHandle* out_handle);
    int32_t  (SC_CDECL *unregister_mod)(ScModHandle self);
    uint32_t (SC_CDECL *get_mod_count)(void);
    int32_t  (SC_CDECL *get_mod_at)(uint32_t index, ScModQueryInfo* out_info);
    int32_t  (SC_CDECL *find_mod)(const char* mod_id, ScModQueryInfo* out_info);
    int32_t  (SC_CDECL *peer_mod_status)(uint32_t peer_id, const char* mod_id, ScPeerModInfo* out_info);

    /* ---- 2. Session, Roster, Authority & Stage ---- */
    int32_t  (SC_CDECL *get_session_info)(ScSessionInfo* out_info);
    uint32_t (SC_CDECL *get_peer_count)(void);
    int32_t  (SC_CDECL *get_peer_info)(uint32_t index, ScPeerInfo* out_info);
    int32_t  (SC_CDECL *get_local_player_key)(char* out_buf, uint32_t buf_cap);
    uint8_t  (SC_CDECL *is_host)(void);
    uint8_t  (SC_CDECL *is_solo)(void);
    uint32_t (SC_CDECL *current_stage)(void);
    uint8_t  (SC_CDECL *is_rivals_mode)(void);

    /* ---- 3. Namespaced Custom Net & Sync Config ---- */
    int32_t  (SC_CDECL *net_register_channel)(ScModHandle self, const char* channel_name, uint32_t flags,
                                              ScChannelId* out_channel);
    int32_t  (SC_CDECL *net_unregister_channel)(ScModHandle self, ScChannelId channel);
    int32_t  (SC_CDECL *net_set_handler)(ScModHandle self, ScChannelId channel, ScNetRecvFn fn, void* user,
                                         ScDestroyFn destroy);
    int32_t  (SC_CDECL *net_send_to_peer)(ScModHandle self, ScChannelId channel, uint32_t peer_id, uint16_t opcode,
                                          const void* data, uint32_t len, uint32_t send_flags);
    int32_t  (SC_CDECL *net_send_to_host)(ScModHandle self, ScChannelId channel, uint16_t opcode,
                                          const void* data, uint32_t len, uint32_t send_flags);
    int32_t  (SC_CDECL *net_broadcast)(ScModHandle self, ScChannelId channel, uint16_t opcode,
                                       const void* data, uint32_t len, uint32_t send_flags);
    int32_t  (SC_CDECL *sync_kv_set)(ScModHandle self, const char* key, const void* data, uint32_t len);
    int32_t  (SC_CDECL *sync_kv_get)(ScModHandle self, const char* key, void* out_buf, uint32_t buf_cap,
                                     uint32_t* out_len);
    int32_t  (SC_CDECL *sync_kv_subscribe)(ScModHandle self, const char* key_prefix, ScSyncKvFn fn, void* user,
                                           ScDestroyFn destroy, ScSubHandle* out_sub);
    int32_t  (SC_CDECL *sync_kv_unsubscribe)(ScSubHandle sub);

    /* ---- 4. Entity, LiveRef, Ext-State & Limit Guards ---- */
    int32_t  (SC_CDECL *entity_from_raw)(void* raw_obj, uint32_t noun_hint, ScEntityHandle* out_handle);
    void*    (SC_CDECL *entity_resolve)(ScEntityHandle handle);
    uint8_t  (SC_CDECL *entity_is_live)(ScEntityHandle handle);
    int32_t  (SC_CDECL *entity_get_net_id)(ScEntityHandle handle, uint32_t* out_net_id);
    int32_t  (SC_CDECL *entity_by_net_id)(uint32_t net_id, ScEntityHandle* out_handle);
    int32_t  (SC_CDECL *entity_set_ext_state)(ScModHandle self, uint32_t net_id, const char* key,
                                              const void* data, uint32_t len);
    int32_t  (SC_CDECL *entity_get_ext_state)(ScModHandle self, uint32_t net_id, const char* key,
                                              void* out_buf, uint32_t buf_cap, uint32_t* out_len);
    int32_t  (SC_CDECL *entity_subscribe_ext_state)(ScModHandle self, const char* key_prefix, ScExtStateFn fn,
                                                    void* user, ScDestroyFn destroy, ScSubHandle* out_sub);
    int32_t  (SC_CDECL *entity_unsubscribe_ext_state)(ScSubHandle sub);
    int32_t  (SC_CDECL *limit_guard_request)(ScModHandle self, ScLimitKind kind, uint32_t requested_cap,
                                             uint32_t* out_effective_cap);

    /* ---- 5. Typed Stage & Subsystem Hook Registration ---- */
    ScHookHandle (SC_CDECL *hook_add)(ScModHandle self, ScHookId hook_id, int32_t priority,
                                      ScHookFn fn, void* user, ScDestroyFn destroy);
    uint8_t      (SC_CDECL *hook_remove)(ScHookHandle handle);

    /* ---- 6. Persistence & Autosave ---- */
    int32_t  (SC_CDECL *store_put_world)(ScModHandle self, const char* key, const void* data, uint32_t len);
    int32_t  (SC_CDECL *store_get_world)(ScModHandle self, const char* key, void* out_buf, uint32_t buf_cap,
                                         uint32_t* out_len);
    int32_t  (SC_CDECL *store_put_player)(ScModHandle self, const char* player_key, const char* key,
                                          const void* data, uint32_t len);
    int32_t  (SC_CDECL *store_get_player)(ScModHandle self, const char* player_key, const char* key,
                                          void* out_buf, uint32_t buf_cap, uint32_t* out_len);
    int32_t  (SC_CDECL *config_get_int)(ScModHandle self, const char* section, const char* key, int32_t def_val);
    int32_t  (SC_CDECL *config_set_int)(ScModHandle self, const char* section, const char* key, int32_t val);
    int32_t  (SC_CDECL *config_get_str)(ScModHandle self, const char* section, const char* key, const char* def_val,
                                        char* out_buf, uint32_t buf_cap);
    int32_t  (SC_CDECL *config_set_str)(ScModHandle self, const char* section, const char* key, const char* val);
    int32_t  (SC_CDECL *autosave_inhibit)(ScModHandle self, uint8_t inhibit, const char* reason);

    /* ---- 7. DBPF, PropertyList & Asset Helpers ---- */
    int32_t  (SC_CDECL *dbpf_gameplay_hash)(uint64_t* out_gameplay_hash, uint64_t* out_asset_hash);
    uint32_t (SC_CDECL *dbpf_package_count)(void);
    int32_t  (SC_CDECL *dbpf_package_info)(uint32_t index, ScPackageInfo* out_info);
    int32_t  (SC_CDECL *part_register_fallback_hint)(ScModHandle self, const ScPartFallbackHint* hint);
    int32_t  (SC_CDECL *prop_override_audit_add)(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id,
                                                 uint64_t value_hash, uint8_t affects_gameplay);
    int32_t  (SC_CDECL *prop_get_u32)(const ScResourceKey* prop_key, uint32_t prop_id, uint32_t* out_val);
    int32_t  (SC_CDECL *prop_set_u32)(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id, uint32_t val);
    int32_t  (SC_CDECL *prop_get_f32)(const ScResourceKey* prop_key, uint32_t prop_id, float* out_val);
    int32_t  (SC_CDECL *prop_set_f32)(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id, float val);

    /* ---- 8. UI, HUD, Options, Overlay, Hotkeys & i18n ---- */
    int32_t  (SC_CDECL *ui_notify)(ScModHandle self, uint32_t notify_kind, const char* utf8_text);
    int32_t  (SC_CDECL *ui_chat_post)(ScModHandle self, const char* utf8_text, uint8_t broadcast);
    int32_t  (SC_CDECL *ui_hud_set_line)(ScModHandle self, const char* slot_key, const char* utf8_text, uint32_t argb);
    int32_t  (SC_CDECL *ui_register_option)(ScModHandle self, const ScModOptionDef* def, ScOptionChangedFn on_change,
                                            void* user, ScDestroyFn destroy);
    int32_t  (SC_CDECL *ui_get_option_int)(ScModHandle self, const char* key, int32_t* out_val);
    int32_t  (SC_CDECL *ui_set_option_int)(ScModHandle self, const char* key, int32_t val);
    int32_t  (SC_CDECL *ui_overlay_text)(ScModHandle self, int32_t x, int32_t y, uint32_t argb, const char* utf8_text);
    int32_t  (SC_CDECL *ui_overlay_tris)(ScModHandle self, const float* xy, uint32_t tri_count, uint32_t argb);
    uint8_t  (SC_CDECL *ui_world_to_screen)(const ScVec3* world_pos, float out_xy[2]);
    int32_t  (SC_CDECL *input_register_hotkey)(ScModHandle self, const char* action_id, uint32_t vk_code,
                                               uint32_t mod_mask, ScHotkeyFn fn, void* user, ScDestroyFn destroy,
                                               ScHotkeyHandle* out_handle);
    int32_t  (SC_CDECL *input_unregister_hotkey)(ScHotkeyHandle handle);
    const char* (SC_CDECL *i18n_get_lang)(void);
    int32_t     (SC_CDECL *i18n_register_string)(ScModHandle self, const char* lang_code, const char* key,
                                                 const char* utf8_value);
    const char* (SC_CDECL *i18n_tr)(ScModHandle self, const char* key, const char* fallback_en);

    /* ---- 9. Threading, Engine Interop & Diagnostics ---- */
    int32_t     (SC_CDECL *run_outside_frame)(ScModHandle self, ScTaskFn fn, ScDestroyFn destroy, void* user);
    int32_t     (SC_CDECL *run_on_main)(ScModHandle self, ScTaskFn fn, ScDestroyFn destroy, void* user);
    uint8_t     (SC_CDECL *inside_frame)(void);
    uintptr_t   (SC_CDECL *sym_lookup)(const char* sym_name);
    uintptr_t   (SC_CDECL *rebase)(uintptr_t va_from_400000);
    void        (SC_CDECL *log)(ScModHandle self, uint32_t level, const char* fmt, ...) SC_PRINTF(3, 4);
    int32_t     (SC_CDECL *diag_set_context)(ScModHandle self, ScDiagContextFn fn, void* user, ScDestroyFn destroy);
    int32_t     (SC_CDECL *get_memory_status)(ScMemoryStatus* out_status);
    uint32_t    (SC_CDECL *get_hook_collision_count)(void);
    double      (SC_CDECL *time_seconds)(void);
    uint64_t    (SC_CDECL *frame_index)(void);
    const char* (SC_CDECL *get_coop_version)(void);

    /* ---- 10. SDK v1.1: Blobs, World Files, Puppet Ext, World Objects, Sidecars & D3D9 ---- */
    int32_t  (SC_CDECL *blob_publish)(ScModHandle self, const uint8_t* bytes, uint32_t len, uint32_t flags,
                                      uint64_t* out_hash64);
    int32_t  (SC_CDECL *blob_request)(ScModHandle self, uint32_t peer_id, uint64_t blob_hash64,
                                      ScBlobCallbackFn cb, void* user, ScDestroyFn destroy);
    uint8_t  (SC_CDECL *blob_has)(ScModHandle self, uint64_t blob_hash64);
    int32_t  (SC_CDECL *blob_read)(ScModHandle self, uint64_t blob_hash64, uint8_t* out_buf, uint32_t cap,
                                   uint32_t* out_len);
    int32_t  (SC_CDECL *world_file_put)(ScModHandle self, const char* key, const uint8_t* bytes, uint32_t len);
    int32_t  (SC_CDECL *world_file_get)(ScModHandle self, const char* key, uint8_t* out_buf, uint32_t cap,
                                        uint32_t* out_len);
    int32_t  (SC_CDECL *world_file_delete)(ScModHandle self, const char* key);
    int32_t  (SC_CDECL *puppet_set_local_ext)(ScModHandle self, uint32_t custom_flags, float f0, float f1, float f2);
    int32_t  (SC_CDECL *puppet_get_peer_ext)(ScModHandle self, uint32_t peer_id, ScPuppetExtState* out_ext);
    int32_t  (SC_CDECL *world_obj_upsert)(ScModHandle self, const ScWorldObjectState* state,
                                          const uint8_t* custom_data, uint32_t custom_len);
    int32_t  (SC_CDECL *world_obj_remove)(ScModHandle self, uint64_t obj_id);
    int32_t  (SC_CDECL *world_obj_get)(ScModHandle self, uint64_t obj_id, ScWorldObjectState* out_state,
                                       uint8_t* out_custom, uint32_t custom_cap, uint32_t* out_custom_len);
    int32_t  (SC_CDECL *world_obj_list)(ScModHandle self, uint32_t planet_id, uint64_t* out_ids, uint32_t cap,
                                        uint32_t* out_count);
    uint64_t (SC_CDECL *world_obj_subscribe)(ScModHandle self, ScWorldObjCallbackFn cb, void* user,
                                             ScDestroyFn destroy);
    int32_t  (SC_CDECL *world_obj_unsubscribe)(ScModHandle self, uint64_t sub_handle);
    int32_t  (SC_CDECL *creation_sidecar_set)(ScModHandle self, const ScResourceKey* creation_key,
                                              uint64_t blob_hash64, const uint8_t* meta_bytes, uint32_t meta_len);
    int32_t  (SC_CDECL *creation_sidecar_get)(ScModHandle self, const ScResourceKey* creation_key,
                                              ScCreationSidecarInfo* out_info, uint8_t* out_meta,
                                              uint32_t meta_cap, uint32_t* out_meta_len);
    uint64_t (SC_CDECL *creation_sidecar_subscribe)(ScModHandle self, ScCreationSidecarCallbackFn cb, void* user,
                                                    ScDestroyFn destroy);
    int32_t  (SC_CDECL *creation_sidecar_unsubscribe)(ScModHandle self, uint64_t sub_handle);
    uint8_t  (SC_CDECL *d3d_inside_overlay)(void);
} ScModApi;

/* =========================================================================
 * 11. Entry-Point Typedefs & Inline Dynamic Bridge Connector
 * ========================================================================= */

/* Native SporeCoop SDK DLL entry points (exported by mods/coop_mods/<id>/<entry>.dll). */
typedef const ScModInfo* (SC_CDECL *ScModMainFn)(const ScModApi* api, ScModHandle self);
typedef int32_t          (SC_CDECL *ScModCanUnloadFn)(void);

/* Exported by coop.dll for external MSVC ModAPI / Ribosome bridge mods. */
typedef const ScModApi*  (SC_CDECL *ScGetApiFn)(uint32_t min_abi_version, uint32_t* out_abi_version);

/*
 * Dynamic single-player-safe connector for external MSVC ModAPI and Ribosome mods.
 * Returns NULL cleanly when coop.dll is not loaded (single-player) or when the loaded
 * coop.dll has an ABI version older than min_abi_version.
 */
static inline const ScModApi* sporecoop_try_connect_ex(uint32_t min_abi_version, uint32_t* out_abi_version)
{
    if (out_abi_version)
        *out_abi_version = 0u;
#if defined(_WIN32) && !defined(SC_NO_WINDOWS_H)
    {
        typedef void* (SC_CDECL *ScSporekitFindExportFn)(const char* sym_name);
        HMODULE kit = GetModuleHandleA("sporekit.dll");
        ScGetApiFn get_api = NULL;
        const ScModApi* api = NULL;
        uint32_t host_ver = 0u;

        if (kit) {
            FARPROC find_raw = GetProcAddress(kit, SC_SPOREKIT_FIND_EXPORT_SYMBOL);
            if (find_raw) {
                ScSporekitFindExportFn find_export = NULL;
                void* sym_ptr = NULL;
                memcpy(&find_export, &find_raw, sizeof(find_export));
                if (find_export)
                    sym_ptr = find_export(SC_GET_API_SYMBOL);
                if (sym_ptr)
                    memcpy(&get_api, &sym_ptr, sizeof(get_api));
            }
        }
        if (!get_api) {
            HMODULE mod = GetModuleHandleA("coop.dll");
            if (mod) {
                FARPROC raw = GetProcAddress(mod, SC_GET_API_SYMBOL);
                if (raw)
                    memcpy(&get_api, &raw, sizeof(get_api));
            }
        }
        if (!get_api)
            return NULL;
        api = get_api(min_abi_version, &host_ver);
        if (out_abi_version)
            *out_abi_version = host_ver;
        if (!api)
            return NULL;
        if (api->abi_version < min_abi_version || api->struct_size < (uint32_t)(offsetof(ScModApi, struct_size) + sizeof(api->struct_size)))
            return NULL;
        return api;
    }
#else
    (void)min_abi_version;
    return NULL;
#endif
}

static inline const ScModApi* sporecoop_try_connect(uint32_t min_abi_version)
{
    return sporecoop_try_connect_ex(min_abi_version, NULL);
}

#ifdef __cplusplus
}
#endif

#endif /* SPORECOOP_MOD_SDK_H */
