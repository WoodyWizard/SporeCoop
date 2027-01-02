// Pure C++20 Modding SDK core engine (portable: compiles on Linux ASan/UBSan and Windows MinGW-32).
// Zero Windows or SporeKit dependencies. Provides:
//   - Canonical FNV-1a mod_id_hash() and pstore-validated store_feature_name() ("mod.<id>")
//   - Zero-dependency parsers for mod.json and Spore ModAPI .sporemod ModInfo.xml
//   - Deterministic dependency & load-order resolver (topological sort, cycles, version checks, claims conflicts)
//   - 3-tier mod/file classifier (13 vanilla/EP1 stock + BP1 + BP2_Data + ModAPI/Ribosome/RTSS detection)
//   - Smart DBPF TGI classifier & post-init PropertyList (UPE) gameplay/asset/required-set hasher
//   - Peer compatibility diff engine (Warn / Strict / Allow) & Discord clipboard formatter
//   - Per-mod + per-peer token-bucket rate limiter (64 KiB/s, 128 KiB burst, 120 pkt/s)
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "net/dbpf.h"
#include "net/protocol.h"
#include "net/wire/mods.h"

namespace modsdk {

// ---------------------------------------------------------------- Canonical Enums (aligned with sdk/include/sporecoop_mod_sdk.h)

enum class ModKind : uint8_t {
    Unknown = 0,
    SdkDll = 1,
    ModApiBridge = 2,
    Package = 3,
    Hybrid = 4,
    ExternalLoader = 5,
};

enum class ModTier : uint8_t {
    ClientOnly = 0,
    AssetCompat = 1,
    GameplaySync = 2,
};

enum class MismatchPolicy : uint8_t {
    Warn = 0,
    Strict = 1,
    Allow = 2,
};

enum class ModOptionKind : uint8_t {
    Toggle = 0,
    Choice = 1,
    IntRange = 2,
};

const char* mod_kind_name(ModKind k);
bool parse_mod_kind(std::string_view s, ModKind& out);

const char* mod_tier_name(ModTier t);
bool parse_mod_tier(std::string_view s, ModTier& out);

const char* mismatch_policy_name(MismatchPolicy p);
bool parse_mismatch_policy(std::string_view s, MismatchPolicy& out);

// ---------------------------------------------------------------- Hashing, Validation & SemVer

// Canonical FNV-1a 32-bit hash of a mod ID (used on the wire in MSG_MOD_NET / MSG_MOD_SYNC).
uint32_t mod_id_hash(const std::string& id);
uint32_t mod_id_hash_sv(std::string_view id);

// Canonical FNV-1a 64-bit hash helper.
uint64_t fnv1a_64(const uint8_t* data, size_t len, uint64_t seed = 0xCBF29CE484222325ull);
uint64_t fnv1a_64_str(std::string_view s, uint64_t seed = 0xCBF29CE484222325ull);

// Deterministic 64-bit FNV-1a + Sip-style ARX mixed content hash (never returns 0; used by blobs & world files).
uint64_t content_hash64(const uint8_t* data, size_t len);
uint64_t content_hash64(const std::vector<uint8_t>& data);

// Validates mod world-file storage key against ^[a-zA-Z0-9._-]{1,64}$, rejecting ".", "..", slashes, colons,
// drive prefixes, trailing dots/spaces, and Windows reserved device names (CON, PRN, AUX, NUL, COM1..9, LPT1..9).
bool is_safe_world_file_key(const std::string& key);

// Validates mod ID against ^[a-z0-9][a-z0-9._-]{1,35}$ (rejects "..", reserved "sporecoop.*" namespace
// except official bundled "sporecoop.compathub", trailing dots/spaces, and Windows reserved device names).
bool is_valid_mod_id(std::string_view id);

// Returns true if query starts with the reserved "@claim:" prefix (zero collision with valid mod IDs).
bool is_claim_query(std::string_view query);

// Parses an api_find_mod() "@claim:<name>" query (non-empty, <= 128 chars, printable ASCII, lowercased).
bool parse_claim_query(std::string_view query, std::string& out_claim_lower);

// Case-insensitive ASCII claim comparison (trims outer ASCII whitespace).
bool claim_equals_ci(std::string_view a, std::string_view b);

// Validates declarative/SDK option key against ^[a-z0-9][a-z0-9._-]{0,47}$ (rejects "kv:" prefix).
bool is_valid_option_key(std::string_view key);

// Validates INI section/key token against ^[A-Za-z0-9._-]{1,64}$ (prevents section/line injection).
bool is_valid_ini_token(std::string_view token);

// Validates pstore feature name against ^[a-z0-9._-]{1,40}$ (mirrors pstore::feature_ok).
bool is_valid_store_feature(std::string_view feature);

// Returns "mod." + sanitized_id, guaranteed to pass ^[a-z0-9._-]{1,40}$ (or "" if unsanitizable).
std::string store_feature_name(std::string_view id);

// Maximum byte length of a mod version string (fits NUL-terminated ScModQueryInfo::version[32]
// and wire::mods::kMaxVersionLen == 32 with zero truncation).
constexpr size_t kMaxModVersionLen = 31;

struct SemVer {
    int major = 0;
    int minor = 0;
    int patch = 0;
    int hotfix = 0;
    std::string prerelease;
    bool valid = false;

    bool operator==(const SemVer& o) const
    {
        return valid == o.valid && major == o.major && minor == o.minor && patch == o.patch &&
               hotfix == o.hotfix && prerelease == o.prerelease;
    }
};

SemVer parse_semver(std::string_view s);
bool is_valid_mod_version(std::string_view s);
int compare_semver(const SemVer& a, const SemVer& b); // -1, 0, +1
bool version_satisfies(std::string_view actual, std::string_view min_required);

// ---------------------------------------------------------------- Manifest Models & Parsers

struct ModDependency {
    std::string id;
    std::string min_version;
    bool optional = false;

    bool operator==(const ModDependency&) const = default;
};

struct ModOptionDecl {
    std::string key;
    std::string label;
    std::string tooltip;
    ModOptionKind kind = ModOptionKind::Toggle;
    int32_t default_val = 0;
    int32_t min_val = 0;
    int32_t max_val = 1;
    std::vector<std::string> choices;
    bool host_synced = false;

    bool operator==(const ModOptionDecl&) const = default;
};

struct ModManifest {
    std::string id;
    std::string name;
    std::string version;
    std::string author;
    std::string description;
    ModKind kind = ModKind::Unknown;
    ModTier tier = ModTier::ClientOnly;
    std::string entry;
    std::vector<std::string> packages;
    std::string min_coop_version;
    std::vector<ModDependency> dependencies;
    std::vector<std::string> load_after;
    std::vector<std::string> load_before;
    std::vector<std::string> claims;
    std::vector<ModOptionDecl> options;
    std::vector<std::string> channels;
};

// Zero-external-dependency recursive-descent parser for SporeCoop mod.json manifests.
bool parse_mod_json(std::string_view json_text, ModManifest& out, std::string* err = nullptr);

// Metadata extracted from Spore ModAPI .sporemod ModInfo.xml.
struct SporeModXmlInfo {
    std::string display_name;
    std::string unique_id;
    std::string version;
    std::string dlls_build;
    std::string installer_system_version;
    std::string description;
    std::vector<std::string> prerequisites;
    std::vector<std::string> components;
    std::vector<std::string> compat_files;
};

// Lightweight zero-dependency parser for Spore ModAPI ModInfo.xml.
bool parse_modinfo_xml(std::string_view xml_text, SporeModXmlInfo& out, std::string* err = nullptr);

// Converts parsed ModInfo.xml metadata into a normalized ModManifest for registry/UI display.
ModManifest modinfo_to_manifest(const SporeModXmlInfo& xml);

// ---------------------------------------------------------------- Dependency & Load-Order Engine

enum class LoadIssueKind : uint8_t {
    MissingDependency = 0,
    VersionMismatch = 1,
    DependencyCycle = 2,
    ClaimsConflict = 3,
    DuplicateId = 4,
    InvalidId = 5,
    CoopVersionTooOld = 6,
};

struct LoadIssue {
    LoadIssueKind kind = LoadIssueKind::MissingDependency;
    std::string mod_id;
    std::string related_id;
    std::string claim_key;
    std::string detail;
};

struct LoadOrderResult {
    std::vector<std::string> order;
    std::vector<std::string> blocked;
    std::vector<LoadIssue> issues;

    bool ok() const { return issues.empty(); }
};

// Deterministic topological sort honoring dependencies, load_after, load_before, and alphabetical tie-break on id.
// Reports missing dependencies, version mismatches, dependency cycles, duplicate/invalid ids, and claims conflicts.
LoadOrderResult resolve_load_order(const std::vector<ModManifest>& mods, std::string_view coop_version = "");

// ---------------------------------------------------------------- 3-Tier File Classifier & DBPF Smart TGI Hasher

enum class FileClassification : uint8_t {
    Unknown = 0,
    StockPackage = 1,
    DlcCreepyCute = 2,
    DlcBotParts = 3,
    CustomPackage = 4,
    NativeSdkDll = 5,
    ModApiDll = 6,
    ExternalLoader = 7,
    CrashHazard = 8,
};

struct FileClassifyResult {
    FileClassification cls = FileClassification::Unknown;
    ModKind suggested_kind = ModKind::Unknown;
    ModTier suggested_tier = ModTier::ClientOnly;
    bool is_stock = false;
    bool is_hazard = false;
    std::string label;
};

// Classifies a filename or path (stock packages, BP1 C&C, BP2_Data Bot Parts, custom .package,
// native SDK DLLs, ModAPI DLLs, external loaders like ribosome.dll/SporeModAPI/SporeModLoader,
// and crash hazards like RTSSHooks.dll).
FileClassifyResult classify_file(std::string_view filename_or_path, bool in_sdk_mods_dir = false,
                                 bool in_mlibs_dir = false);

// Well-known Spore DBPF Type IDs & Group IDs for TGI classification.
namespace tgi {
constexpr uint32_t kTypeProp = 0x00B1B104u;        // .prop PropertyList
constexpr uint32_t kTypeEffDir = 0xEA5118B0u;      // .effdir effect / gameplay trigger directory
constexpr uint32_t kTypeTuning = 0x0248E873u;      // tuning / trigger table
constexpr uint32_t kTypeBehavior = 0x02AE0C7Eu;    // behavior tree / state tuning
constexpr uint32_t kTypeXml = 0x029E333Bu;         // gameplay config XML
constexpr uint32_t kTypeSpui = 0x02DC343Fu;        // .spui UTFWin UI layout (cosmetic)
constexpr uint32_t kTypeRw4 = 0x2F4E681Bu;         // .rw4 RenderWare4 mesh/texture (cosmetic)
constexpr uint32_t kTypeRaster = 0x2F4E681Cu;      // .raster texture (cosmetic)
constexpr uint32_t kTypeDds = 0x00B2D882u;         // .dds texture (cosmetic)
constexpr uint32_t kTypePng = 0x2F7D0004u;         // .png texture/icon (cosmetic)
constexpr uint32_t kTypeSns = 0x01EEF63Au;         // .sns audio stream (cosmetic)
constexpr uint32_t kTypeAudioBank = 0x02B9F662u;   // .abnk audio bank (cosmetic)
constexpr uint32_t kTypeLocale = 0x02FABF01u;      // .locale localized text (cosmetic)
constexpr uint32_t kTypeShader = 0x469A3F7Du;      // .smt compiled shader (cosmetic)

// Known cosmetic / UI / camera / graphics / paint .prop groups (excluded from gameplay hash).
constexpr uint32_t kGroupUiStyle = 0x02DC343Fu;
constexpr uint32_t kGroupUiLayout = 0x04073000u;
constexpr uint32_t kGroupCamera = 0x40410100u;
constexpr uint32_t kGroupGraphics = 0x40410200u;
constexpr uint32_t kGroupLighting = 0x02B1E100u;
constexpr uint32_t kGroupAudioProp = 0x40410300u;
constexpr uint32_t kGroupEditorBg = 0x40606000u;
constexpr uint32_t kGroupSkinPaints = 0x406A0200u;
constexpr uint32_t kGroupCosmeticFx = 0x406A0300u;

// Rigblock / creation part .prop groups (classified as AssetPart -> Tier AssetCompat).
constexpr uint32_t kGroupCellParts = 0x40616000u;
constexpr uint32_t kGroupCreatureParts = 0x40626000u;
constexpr uint32_t kGroupBuildingParts = 0x40636000u;
constexpr uint32_t kGroupVehicleParts = 0x40646000u;
constexpr uint32_t kGroupOutfitterParts = 0x40656000u;
} // namespace tgi

enum class TgiCategory : uint8_t {
    CosmeticClientOnly = 0,
    AssetPart = 1,
    GameplayCritical = 2,
};

TgiCategory classify_tgi(uint32_t type, uint32_t group, uint32_t instance = 0);

// Post-init App::PropertyList override audit entry (for Universal Property Enhancer / UPE compatibility).
struct PropAuditEntry {
    uint32_t group = 0;
    uint32_t instance = 0;
    uint32_t prop_id = 0;
    std::vector<uint8_t> value_bytes;

    bool operator==(const PropAuditEntry&) const = default;
};

struct PackageHashSummary {
    uint64_t gameplay_hash = 0;
    uint64_t asset_hash = 0;
    uint64_t cosmetic_hash = 0;
    uint32_t gameplay_records = 0;
    uint32_t asset_records = 0;
    uint32_t cosmetic_records = 0;
    uint32_t upe_audit_entries = 0;
    ModTier inferred_tier = ModTier::ClientOnly;
};

// Incremental streaming accumulator matching hash_tgi_records() bit-for-bit (same seeds,
// 'R'/'U' domain tags, u64 byte-length framing, and Gameplay/Asset/Cosmetic separation).
// Callers must feed DBPF records sorted by (type, group, instance) to match hash_tgi_records().
class TgiHashAccumulator {
public:
    TgiHashAccumulator();

    void add_record(uint32_t type, uint32_t group, uint32_t instance, const uint8_t* data, size_t len);
    void add_upe_audits(const std::vector<PropAuditEntry>& upe_audits);
    PackageHashSummary finish() const;

private:
    uint64_t gh_ = 0;
    uint64_t ah_ = 0;
    uint64_t ch_ = 0;
    bool has_g_ = false;
    bool has_a_ = false;
    bool has_c_ = false;
    uint32_t gameplay_records_ = 0;
    uint32_t asset_records_ = 0;
    uint32_t cosmetic_records_ = 0;
    uint32_t upe_audit_entries_ = 0;
};

// Combines per-package gameplay/asset hashes and post-init UPE PropertyList audits deterministically
// (order-independent over both package hashes and UPE audits; filters UPE audits by TgiCategory).
void combine_package_and_upe_hashes(const std::vector<std::pair<uint64_t, uint64_t>>& pkg_gp_asset_hashes,
                                    const std::vector<PropAuditEntry>& upe_audits, uint64_t& out_gameplay_hash,
                                    uint64_t& out_asset_hash);

// Parses a DBPF 3.0 / DBBF package in memory and computes separated gameplay/asset/cosmetic 64-bit hashes,
// mixing in any post-init UPE PropertyList audit entries deterministically.
bool hash_dbpf_package(const std::vector<uint8_t>& package_bytes, PackageHashSummary& out,
                       const std::vector<PropAuditEntry>& upe_audits = {});

// Directly hashes decoded DBPF records + optional UPE audit entries.
PackageHashSummary hash_tgi_records(const std::vector<dbpf::Record>& records,
                                    const std::vector<PropAuditEntry>& upe_audits = {});

// Computes canonical 64-bit required_set_hash over enabled GameplaySync entries + gameplay-critical UPE audits.
uint64_t compute_required_set_hash(const std::vector<wire::mods::ModManifestEntry>& entries,
                                   const std::vector<PropAuditEntry>& upe_audits = {});

// Builds the 16-byte HELLO/WELCOME CAP_MODS digest from the local manifest entries, policy, and UPE audits.
net::ModHandshakeDigest build_handshake_digest(const std::vector<wire::mods::ModManifestEntry>& entries,
                                               MismatchPolicy policy,
                                               const std::vector<PropAuditEntry>& upe_audits = {});

// Evaluates Strict-policy incoming handshake compatibility against both required_count AND required_set_hash
// (catching gameplay-critical property audit diffs even when required_count == 0).
// Permits legacy non-CAP_MODS vanilla peers only when local required_count == 0 && required_set_hash == 0.
bool evaluate_strict_handshake(const net::ModHandshakeDigest& local, bool peer_has_mods,
                               const net::ModHandshakeDigest& peer, std::string& reject_reason);

// ---------------------------------------------------------------- Runtime Policy, Lifecycle, Store & UTF-8 Helpers

// Effective runtime activation check for compatibility manifests: still-loaded mods/packages stay in the
// manifest until unload/restart even if toggled enabled=false for next-start config.
constexpr bool is_runtime_active_for_manifest(bool is_external_info, bool loaded)
{
    return !is_external_info && loaded;
}

// Exposes metadata-only ModInfo.xml / external loader records as ExternalLoader so they never trigger
// native-first auto-yield in CompatHub or bridge discovery.
constexpr ModKind effective_query_mod_kind(ModKind declared_kind, bool is_external_info)
{
    return is_external_info ? ModKind::ExternalLoader : declared_kind;
}

// Selects the effective mismatch policy (host's policy when connected as a Client, local policy on Host/Solo).
constexpr MismatchPolicy effective_mismatch_policy(bool connected, bool is_host, MismatchPolicy local_policy,
                                                   MismatchPolicy host_policy)
{
    return (connected && !is_host) ? host_policy : local_policy;
}

// Public ScEvSessionEnd::reason ABI constants (sdk/include/sporecoop_mod_sdk.h).
constexpr uint32_t kSdkSessionEndLeave = 0u;
constexpr uint32_t kSdkSessionEndDisconnect = 1u;
constexpr uint32_t kSdkSessionEndKicked = 2u;
constexpr uint32_t kSdkSessionEndUnload = 3u;
constexpr uint32_t kSdkSessionEndShutdown = 4u;

// Maps internal coop_core::EndPath ordinals (0=Leave, 1=Unload, 2=Restart, 3=Disconnect) to ScEvSessionEnd::reason.
uint32_t end_path_to_sdk_reason(uint8_t end_path, bool was_kicked = false);

// UTF-8 code-point boundary-aware truncation for fixed-capacity SDK C buffers.
size_t utf8_cut_bytes_sv(std::string_view src, size_t max_bytes);
size_t copy_utf8_trunc(char* dst, size_t cap, std::string_view src);

// Numbered INI chunk codec for disabled mod IDs (each chunk stays strictly below SporeKit's 1024-char INI buffer).
constexpr size_t kDisabledChunkMaxChars = 768;
constexpr int kMaxDisabledChunks = 64;
std::vector<std::string> encode_disabled_id_chunks(const std::set<std::string>& ids,
                                                   size_t max_chunk_chars = kDisabledChunkMaxChars);
void decode_disabled_id_csv(std::string_view csv, std::set<std::string>& out);

// Store cache identity binding guard (prevents stale world A caches from merging into or overwriting world B).
struct StoreCacheBinding {
    enum class HydrateAction : uint8_t {
        None = 0,
        ClearClosed = 1,
        ClearAndLoad = 2,
        MergeUnbound = 3,
    };

    uint32_t serial = 0;
    std::string world;
    bool awaiting_tick = false;

    void on_world_change()
    {
        serial = 0;
        world.clear();
        awaiting_tick = true;
    }
    void on_tick_ready() { awaiting_tick = false; }
    void reset()
    {
        serial = 0;
        world.clear();
        awaiting_tick = false;
    }
    HydrateAction decide_hydrate(bool store_open, uint32_t cur_serial, std::string_view cur_world,
                                 bool from_opened_cb);
    void commit_hydrated(uint32_t cur_serial, std::string_view cur_world);
    void commit_closed();
    bool can_save_to(std::string_view store_world) const
    {
        return !awaiting_tick && !store_world.empty() && !world.empty() && world == store_world;
    }
};

// Runtime required-dependency activation verifier (for transitive DLL failure propagation & deferred package deps).
enum class DepActivationState : uint8_t {
    Missing = 0,
    Active = 1,
    Failed = 2,
    PendingPackage = 3,
};

struct DepCheckResult {
    bool ready = true;
    bool deferred_for_package = false;
    std::string failed_dep_id;
    std::string reason;
};

DepCheckResult check_runtime_dep_activation(const ModManifest& mod,
                                            const std::map<std::string, DepActivationState>& dep_states);

// ---------------------------------------------------------------- Peer Compatibility Diff Engine

enum class PeerModStatus : uint8_t {
    Matched = 0,
    Missing = 1,
    Extra = 2,
    VersionMismatch = 3,
    HashMismatch = 4,
    ClientOnly = 5,
};

enum class OverallMatchStatus : uint8_t {
    Matched = 0,
    ClientOnlyDiffs = 1,
    OptionalDiffs = 2,
    Mismatch = 3,
};

const char* peer_mod_status_name(PeerModStatus s);
const char* overall_match_status_name(OverallMatchStatus s);

struct ModDiffEntry {
    std::string id;
    ModKind kind = ModKind::Unknown;
    ModTier tier = ModTier::ClientOnly;
    PeerModStatus status = PeerModStatus::Matched;
    std::string host_version;
    std::string peer_version;
    uint64_t host_hash64 = 0;
    uint64_t peer_hash64 = 0;
    bool blocking = false;
};

struct ModMatchReport {
    OverallMatchStatus overall_status = OverallMatchStatus::Matched;
    MismatchPolicy policy = MismatchPolicy::Warn;
    bool allow_join = true;
    uint32_t matched_count = 0;
    uint32_t client_only_diff_count = 0;
    uint32_t optional_diff_count = 0;
    uint32_t mismatch_count = 0;
    std::vector<ModDiffEntry> entries;
    std::string summary;
};

ModMatchReport compute_mod_diff(const std::vector<wire::mods::ModManifestEntry>& host_mods,
                                const std::vector<wire::mods::ModManifestEntry>& peer_mods, MismatchPolicy policy);

// Formats a clean, Discord-friendly plain-text modlist summary (zero U+2014 em dashes).
std::string format_modlist_clipboard(const std::vector<wire::mods::ModManifestEntry>& mods,
                                     std::string_view coop_version = "", const ModMatchReport* report = nullptr);

// ---------------------------------------------------------------- Per-Mod + Per-Peer Rate Limiter

class ModNetLimiter {
public:
    static constexpr double kDefaultBytesPerSec = 64.0 * 1024.0;      // 64 KiB/s sustained per (peer, mod)
    static constexpr double kDefaultBurstBytes = 128.0 * 1024.0;      // 128 KiB burst per (peer, mod)
    static constexpr double kDefaultPacketsPerSec = 120.0;            // 120 pkt/s sustained per (peer, mod)
    static constexpr double kDefaultPacketBurst = 120.0;              // 120 pkt burst per (peer, mod)
    static constexpr double kDefaultPeerBytesPerSec = 256.0 * 1024.0; // 256 KiB/s aggregate per peer
    static constexpr double kDefaultPeerBurstBytes = 512.0 * 1024.0;  // 512 KiB aggregate burst per peer
    static constexpr double kDefaultPeerPacketsPerSec = 300.0;        // 300 pkt/s aggregate per peer
    static constexpr double kDefaultPeerPacketBurst = 300.0;          // 300 pkt aggregate burst per peer
    static constexpr size_t kMaxBuckets = 1024;
    static constexpr size_t kMaxBucketsPerPeer = 256;

    struct Stats {
        uint64_t accepted_packets = 0;
        uint64_t accepted_bytes = 0;
        uint64_t dropped_packets = 0;
        uint64_t dropped_bytes = 0;
        size_t active_buckets = 0;
    };

    explicit ModNetLimiter(double bytes_per_sec = kDefaultBytesPerSec, double burst_bytes = kDefaultBurstBytes,
                           double packets_per_sec = kDefaultPacketsPerSec,
                           double packet_burst = kDefaultPacketBurst,
                           double peer_bytes_per_sec = kDefaultPeerBytesPerSec,
                           double peer_burst_bytes = kDefaultPeerBurstBytes,
                           double peer_packets_per_sec = kDefaultPeerPacketsPerSec,
                           double peer_packet_burst = kDefaultPeerPacketBurst);

    // Returns true if the packet is within BOTH the per-peer aggregate budget and this
    // (peer_id, mod_id_hash) bucket's byte and packet budgets.
    bool allow(uint8_t peer_id, uint32_t mod_id_hash, size_t packet_bytes, double now_sec);

    void forget_peer(uint8_t peer_id);
    void forget_mod(uint32_t mod_id_hash);
    void clear();

    Stats stats() const;
    bool bucket_stats(uint8_t peer_id, uint32_t mod_id_hash, Stats& out) const;
    size_t peer_bucket_count(uint8_t peer_id) const;

private:
    struct BucketKey {
        uint8_t peer_id = 0;
        uint32_t mod_id_hash = 0;
        bool operator<(const BucketKey& o) const
        {
            return peer_id != o.peer_id ? peer_id < o.peer_id : mod_id_hash < o.mod_id_hash;
        }
    };
    struct Bucket {
        double byte_tokens = 0.0;
        double pkt_tokens = 0.0;
        double last_refill_sec = 0.0;
        bool initialized = false;
        uint64_t accepted_packets = 0;
        uint64_t accepted_bytes = 0;
        uint64_t dropped_packets = 0;
        uint64_t dropped_bytes = 0;
    };

    double bytes_per_sec_;
    double burst_bytes_;
    double packets_per_sec_;
    double packet_burst_;
    double peer_bytes_per_sec_;
    double peer_burst_bytes_;
    double peer_packets_per_sec_;
    double peer_packet_burst_;
    std::map<uint8_t, Bucket> peer_buckets_;
    std::map<BucketKey, Bucket> buckets_;
    uint64_t total_accepted_packets_ = 0;
    uint64_t total_accepted_bytes_ = 0;
    uint64_t total_dropped_packets_ = 0;
    uint64_t total_dropped_bytes_ = 0;

    void evict_oldest_for_peer(uint8_t peer_id);
    void evict_oldest_if_full();
};

// Per-peer rate limiter for MSG_MOD_MANIFEST (default: 2 packets / 5 s, burst 4).
class ModManifestLimiter {
public:
    static constexpr double kDefaultPacketsPerSec = 2.0 / 5.0;
    static constexpr double kDefaultBurst = 4.0;

    explicit ModManifestLimiter(double packets_per_sec = kDefaultPacketsPerSec, double burst = kDefaultBurst);

    bool allow(uint8_t peer_id, double now_sec);
    void forget_peer(uint8_t peer_id);
    void clear();

private:
    struct PeerBucket {
        double tokens = 0.0;
        double last_refill_sec = 0.0;
    };
    double packets_per_sec_;
    double burst_;
    std::map<uint8_t, PeerBucket> peers_;
};

// Per-peer rate limiter for paginated MSG_MOD_MANIFEST sequences (default: 20 pages / 5 s, burst 40).
// Covers a full 16-page connect + 16-page ACK burst (32 pages in 1 RTT) plus headroom while blocking floods.
class ManifestPageLimiter {
public:
    static constexpr double kDefaultPagesPerSec = 20.0 / 5.0; // 4.0 pages/s sustained
    static constexpr double kDefaultBurst = 40.0;             // >= 2 * kMaxManifestPages (32) + headroom
    static constexpr size_t kMaxPeers = 64;

    explicit ManifestPageLimiter(double pages_per_sec = kDefaultPagesPerSec, double burst = kDefaultBurst);

    bool allow(uint8_t peer_id, double now_sec);
    void forget_peer(uint8_t peer_id);
    void clear();
    size_t tracked_peers() const { return peers_.size(); }

private:
    struct PeerBucket {
        double tokens = 0.0;
        double last_refill_sec = 0.0;
    };
    double pages_per_sec_;
    double burst_;
    std::map<uint8_t, PeerBucket> peers_;
};

// Dedicated fair per-peer token bucket for MSG_MOD_BLOB transfers (512 KiB/s sustained, 1 MiB burst).
// Kept separate from ModNetLimiter so multi-MiB asset transfers never starve gameplay RPCs.
class BlobTransferLimiter {
public:
    static constexpr double kDefaultBytesPerSec = 512.0 * 1024.0; // 512 KiB/s sustained per peer
    static constexpr double kDefaultBurstBytes = 1024.0 * 1024.0; // 1 MiB burst per peer
    static constexpr size_t kMaxPeers = 64;

    struct Stats {
        uint64_t accepted_chunks = 0;
        uint64_t accepted_bytes = 0;
        uint64_t dropped_chunks = 0;
        uint64_t dropped_bytes = 0;
        size_t active_peers = 0;
    };

    explicit BlobTransferLimiter(double bytes_per_sec = kDefaultBytesPerSec, double burst_bytes = kDefaultBurstBytes);

    bool allow(uint8_t peer_id, size_t bytes, double now_sec);
    void forget_peer(uint8_t peer_id);
    void clear();
    Stats stats() const;
    double available_bytes(uint8_t peer_id, double now_sec) const;

private:
    struct PeerBucket {
        double tokens = 0.0;
        double last_refill_sec = 0.0;
    };
    double bytes_per_sec_;
    double burst_bytes_;
    std::map<uint8_t, PeerBucket> peers_;
    uint64_t accepted_chunks_ = 0;
    uint64_t accepted_bytes_ = 0;
    uint64_t dropped_chunks_ = 0;
    uint64_t dropped_bytes_ = 0;
};

// ---------------------------------------------------------------- Blob Chunk & Manifest Page Assemblers

// Bounded chunk reassembler for MSG_MOD_BLOB (86): up to 8 active blobs, 8 MiB max, 256 chunks max.
// Handles out-of-order chunks, ignores duplicates, rejects size/chunk mismatches, verifies content_hash64
// on completion, and supports stale expiry and peer disconnect cleanup.
class BlobTransferAssembler {
public:
    static constexpr size_t kMaxActiveBlobs = 8;
    static constexpr uint32_t kMaxBlobBytes = wire::mods::kMaxBlobBytes;
    static constexpr uint16_t kMaxBlobChunks = wire::mods::kMaxBlobChunks;
    static constexpr size_t kChunkSize = wire::mods::kMaxBlobChunkBytes;
    static constexpr double kDefaultStaleSec = 30.0;

    enum class Status : uint8_t {
        InProgress = 0,
        Duplicate = 1,
        Complete = 2,
        HashMismatch = 3,
        Rejected = 4,
    };

    struct CompletedBlob {
        uint8_t sender_peer = 0;
        uint32_t mod_id_hash = 0;
        uint64_t blob_hash64 = 0;
        uint8_t flags = wire::mods::BF_NONE;
        std::vector<uint8_t> data;
    };

    Status push_chunk(uint8_t sender_peer, const wire::mods::ModBlobMsg& msg, double now_sec,
                      CompletedBlob* completed_out = nullptr);

    size_t prune_stale(double now_sec, double max_age_sec = kDefaultStaleSec);
    size_t forget_peer(uint8_t peer_id);
    void clear();

    size_t active_count() const { return active_.size(); }
    bool has_active(uint8_t sender_peer, uint32_t mod_id_hash, uint64_t blob_hash64) const;

    // Splits a binary blob into valid wire::mods::ModBlobMsg BLOB_CHUNK packets (default 32 KiB chunks).
    static std::vector<wire::mods::ModBlobMsg> split_blob(uint8_t sender_peer, uint8_t target_peer,
                                                          uint32_t mod_id_hash, const uint8_t* data, size_t len,
                                                          uint8_t flags = wire::mods::BF_NONE,
                                                          size_t chunk_size = kChunkSize,
                                                          uint64_t* out_hash64 = nullptr);

private:
    struct TransferKey {
        uint8_t sender_peer = 0;
        uint32_t mod_id_hash = 0;
        uint64_t blob_hash64 = 0;
        bool operator<(const TransferKey& o) const
        {
            if (sender_peer != o.sender_peer)
                return sender_peer < o.sender_peer;
            if (mod_id_hash != o.mod_id_hash)
                return mod_id_hash < o.mod_id_hash;
            return blob_hash64 < o.blob_hash64;
        }
    };
    struct ActiveTransfer {
        uint32_t total_size = 0;
        uint16_t chunk_count = 0;
        uint16_t received_chunks = 0;
        size_t received_bytes = 0;
        uint8_t flags = 0;
        double last_activity_sec = 0.0;
        std::vector<uint8_t> received;
        std::vector<std::vector<uint8_t>> chunks;
    };
    std::map<TransferKey, ActiveTransfer> active_;
};

// Reassembles multi-page MSG_MOD_MANIFEST (83) sequences (1..16 pages, up to 4,096 entries per peer).
// Handles single-page fast path, resets cleanly on new manifest_seq, enforces per-peer bounds,
// and cleans up on peer disconnect.
class ManifestPageAssembler {
public:
    static constexpr uint16_t kMaxPages = (uint16_t)wire::mods::kMaxManifestPages;
    static constexpr size_t kMaxEntriesPerPeer = wire::mods::kMaxManifestTotalEntries;
    static constexpr size_t kMaxPeers = 64;

    enum class Status : uint8_t {
        InProgress = 0,
        Duplicate = 1,
        Complete = 2,
        Rejected = 3,
    };

    struct CompletedManifest {
        uint8_t sender_peer = 0;
        uint8_t msg_flags = wire::mods::MF_NONE;
        uint8_t mismatch_policy = 0;
        uint8_t diff_status = 0;
        uint16_t mod_proto_ver = wire::mods::kModProtoVersion;
        uint16_t required_count = 0;
        uint16_t optional_count = 0;
        uint64_t required_set_hash = 0;
        std::string status_text;
        uint32_t manifest_seq = 0;
        std::vector<wire::mods::ModManifestEntry> entries;
    };

    Status push_page(uint8_t peer_id, const wire::mods::ModManifestMsg& msg,
                     CompletedManifest* completed_out = nullptr);

    void forget_peer(uint8_t peer_id);
    void clear();
    size_t pending_count() const { return pending_.size(); }
    bool has_pending(uint8_t peer_id) const { return pending_.find(peer_id) != pending_.end(); }

    // Splits a ModManifestMsg (up to 4,096 entries) into 1..16 paginated ModManifestMsg packets.
    static std::vector<wire::mods::ModManifestMsg> paginate(const wire::mods::ModManifestMsg& base,
                                                            uint32_t manifest_seq = 0);

private:
    struct PendingManifest {
        uint32_t manifest_seq = 0;
        uint16_t page_count = 0;
        uint16_t received_pages = 0;
        uint32_t total_entries = 0;
        size_t received_entries = 0;
        bool has_page0_meta = false;
        CompletedManifest meta;
        std::vector<uint8_t> received;
        std::vector<std::vector<wire::mods::ModManifestEntry>> pages;
    };
    std::map<uint8_t, PendingManifest> pending_;
};

// ---------------------------------------------------------------- Replicated World Object Store & Creation Sidecar Registry

struct WorldObjectRecord {
    uint32_t mod_id_hash = 0;
    uint64_t object_id = 0;
    uint8_t owner_peer = 0;
    uint32_t flags = 0;
    uint32_t planet_id = 0;
    uint32_t type_id = 0;
    uint32_t model_instance = 0;
    uint32_t model_type = 0;
    uint32_t model_group = 0;
    float pos[3] = {0.f, 0.f, 0.f};
    float rot[4] = {0.f, 0.f, 0.f, 1.f};
    float scale = 1.f;
    uint32_t revision = 0;
    std::vector<uint8_t> custom_data;

    bool operator==(const WorldObjectRecord&) const = default;

    wire::mods::WorldObjectPayload to_payload(uint8_t op = wire::mods::OBJ_OP_SPAWN) const;
    static WorldObjectRecord from_payload(uint32_t mod_id_hash, const wire::mods::WorldObjectPayload& p);
};

// Bounded replicated custom world-object store (4,096 per mod, 16,384 total, 512 B custom payload).
class WorldObjectStore {
public:
    static constexpr size_t kMaxPerMod = 4096;
    static constexpr size_t kMaxTotal = 16384;
    static constexpr size_t kMaxCustomBytes = wire::mods::kMaxWorldObjectCustomBytes;

    bool upsert(const WorldObjectRecord& rec);
    bool remove(uint32_t mod_id_hash, uint64_t object_id);
    bool get(uint32_t mod_id_hash, uint64_t object_id, WorldObjectRecord& out) const;
    std::vector<WorldObjectRecord> list_by_planet(uint32_t planet_id, uint32_t mod_id_hash = 0) const;
    std::vector<WorldObjectRecord> snapshot_all(uint32_t mod_id_hash = 0) const;
    size_t clear_mod(uint32_t mod_id_hash);
    void clear_all();

    size_t total_count() const { return objects_.size(); }
    size_t mod_count(uint32_t mod_id_hash) const;
    size_t peer_count(uint32_t mod_id_hash, uint8_t owner_peer) const;
    size_t non_host_count(uint32_t mod_id_hash) const;

private:
    struct ObjectKey {
        uint32_t mod_id_hash = 0;
        uint64_t object_id = 0;
        bool operator<(const ObjectKey& o) const
        {
            return mod_id_hash != o.mod_id_hash ? mod_id_hash < o.mod_id_hash : object_id < o.object_id;
        }
    };
    std::map<ObjectKey, WorldObjectRecord> objects_;
    std::map<uint32_t, size_t> per_mod_count_;
};

struct CreationSidecarRecord {
    uint32_t mod_id_hash = 0;
    uint32_t creation_instance = 0;
    uint32_t creation_type = 0;
    uint32_t creation_group = 0;
    uint64_t blob_hash64 = 0;
    uint32_t blob_size = 0;
    uint32_t revision = 0;
    uint8_t flags = wire::mods::SIDECAR_FLAG_NONE;
    std::string mime_or_tag;
    std::vector<uint8_t> metadata;

    bool operator==(const CreationSidecarRecord&) const = default;

    wire::mods::CreationSidecarPayload to_payload() const;
    static CreationSidecarRecord from_payload(uint32_t mod_id_hash, const wire::mods::CreationSidecarPayload& p);
};

// Bounded per-creation sidecar metadata registry keyed by (mod_id_hash, creation_inst, creation_group).
// Caps at 2,048 entries per mod and 8,192 B metadata per sidecar.
class CreationSidecarRegistry {
public:
    static constexpr size_t kMaxPerMod = 2048;
    static constexpr size_t kMaxTotal = 16384;
    static constexpr size_t kMaxMetaBytes = wire::mods::kMaxCreationSidecarMetaBytes;

    bool set(const CreationSidecarRecord& rec);
    bool get(uint32_t mod_id_hash, uint32_t creation_inst, uint32_t creation_group, CreationSidecarRecord& out) const;
    bool remove(uint32_t mod_id_hash, uint32_t creation_inst, uint32_t creation_group);
    std::vector<CreationSidecarRecord> list_for_mod(uint32_t mod_id_hash) const;
    size_t remove_mod(uint32_t mod_id_hash);
    void clear_all();

    size_t total_count() const { return records_.size(); }
    size_t mod_count(uint32_t mod_id_hash) const;

private:
    struct SidecarKey {
        uint32_t mod_id_hash = 0;
        uint32_t creation_instance = 0;
        uint32_t creation_group = 0;
        bool operator<(const SidecarKey& o) const
        {
            if (mod_id_hash != o.mod_id_hash)
                return mod_id_hash < o.mod_id_hash;
            if (creation_instance != o.creation_instance)
                return creation_instance < o.creation_instance;
            return creation_group < o.creation_group;
        }
    };
    std::map<SidecarKey, CreationSidecarRecord> records_;
    std::map<uint32_t, size_t> per_mod_count_;
};

} // namespace modsdk
