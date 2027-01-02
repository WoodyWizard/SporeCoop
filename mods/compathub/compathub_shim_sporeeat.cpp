// SporeCoop CompatHub - SporeEat / Spainter / No Man's Spore Runtime Shim (#101)
//
// 100% standalone 32-bit SDK v1.1 translation unit (ZERO mods/coop/* includes).
// Activates ONLY when (rt.opts.enabled && has_shim(summary, SHIM_SPOREEAT)).
//
// Capabilities:
//   1. Spainter DDS texture sheet sync (%LOCALAPPDATA%\SporeEat\dibujos\sheet_%08X.dds)
//      via SDK v1.1 blob_publish / blob_request + creation_sidecar + OP_SPOREEAT_DDS_ANNOUNCE,
//      preserving local_authored provenance across reconnects via published_session_gen.
//   2. Per-world SporeEat file sync (strict allowlist, max 16 files, <= 4 MiB each, <= 32 MiB/session)
//      via Host blob_publish + sync_kv_set("se_wfiles") and Guest sync_kv_subscribe +
//      blob_request(0, hash) + world_file_put + atomic disk materialization.
//   3. Dive / 3 Flight styles / Sleep / Emote / Grab puppet pose sync via SC_HOOK_CREATURE_ACTION,
//      SC_HOOK_PLAY_ANIMATION, puppet_set_local_ext, and SC_HOOK_PUPPET_POSE (skip_ground_clamp +
//      bounded finite altitude/depth offset).
//   4. Replicated custom world objects (Build mode props, Space on-foot fauna, dropped food)
//      via SDK v1.1 world_obj_subscribe (scoped to CompatHub's namespace) and optional
//      OP_SPOREEAT_STATE "SEWO" updates.
//   5. EatDepth D3D9 coexistence via SC_HOOK_D3D_RESET and d3d_inside_overlay().

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <deque>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "compathub_shims.h"
#include "compathub_sporeeat_logic.h"

namespace compathub::shim_sporeeat {

namespace {

using namespace compathub::sporeeat_logic;

// SporeEat posture bitflags carried in ScPuppetExtState::custom_flags.
constexpr uint32_t kSeFlagDive   = 1u << 0;
constexpr uint32_t kSeFlagFlight = 1u << 1;
constexpr uint32_t kSeFlagSleep  = 1u << 2;
constexpr uint32_t kSeFlagEmote  = 1u << 3;
constexpr uint32_t kSeFlagGrab   = 1u << 4;

// Spainter sidecar / net-announcement magic tag ("SPNT").
constexpr uint8_t  kSpntMagic[4]    = {'S', 'P', 'N', 'T'};
constexpr uint32_t kSpntSidecarSize = 12u; // "SPNT" + u32 sheet_instance + u32 dds_size
constexpr uint32_t kSpntNetSize     = 16u; // "SPNT" + u32 sheet_instance + u64 blob_hash64

// Spore texture resource type/group used when publishing standalone Spainter sheet sidecars.
constexpr uint32_t kSpainterCreationType  = 0x2F4E681Bu;
constexpr uint32_t kSpainterCreationGroup = 0x40626200u;

// Security & bounded-scan limits.
constexpr size_t   kMaxDdsScanFiles           = 64u;
constexpr size_t   kMaxKnownSheets            = 128u;
constexpr size_t   kMaxInflightBlobs          = 8u;
constexpr size_t   kMaxInflightWfileBlobs     = 4u;
constexpr size_t   kMaxDdsPublishPerTick      = 2u;
constexpr uint32_t kMaxRemoteDdsPerPeer       = 16u;
constexpr uint64_t kMaxRemoteDdsBytesPerPeer  = 32ull * 1024ull * 1024ull;
constexpr uint64_t kMaxRemoteDdsBytesSession  = 64ull * 1024ull * 1024ull;
constexpr uint32_t kMaxRemoteDdsWritesPerBurst = 2u;
constexpr double   kDdsPollIntervalSec        = 2.0;
constexpr float    kMinAltOffset              = -200.0f;
constexpr float    kMaxAltOffset              = 500.0f;
constexpr uint32_t kMinDdsBytes               = 129u; // 4-byte magic + 124-byte DDS_HEADER + >= 1 pixel byte
constexpr uint32_t kDdsHeaderSize             = 124u;
constexpr uint32_t kDdsPixelFormatSize        = 32u;
constexpr uint32_t kMaxDdsDimension           = 8192u;

using KnownSheet = DdsSheetRecord;

struct PeerDdsQuota {
    uint32_t sheets_written = 0u;
    uint64_t bytes_written  = 0ull;
};

struct AppliedWfile {
    uint64_t blob_hash64 = 0ull;
    uint32_t size_bytes  = 0u;
};

struct TrackedWorldObj {
    ScWorldObjectState   state{};
    std::vector<uint8_t> custom;
};

struct ShimState {
    CompatHubRuntime* rt                = nullptr;
    bool              initialized       = false;
    bool              alive             = false;
    bool              was_in_session    = false;
    uint32_t          generation        = 1u;
    uint32_t          wfiles_generation = 1u;
    uint32_t          dds_session_gen   = 0u;

    // Active sub-feature gates.
    bool active_dds    = false;
    bool active_pose   = false;
    bool active_wobj   = false;
    bool active_wfiles = false;
    bool active_d3d    = false;

    // Registered SDK hooks & subscriptions (all released on disable or shutdown).
    ScHookHandle h_creation_ser    = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_creature_action = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_play_anim       = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_puppet_pose     = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_d3d_reset       = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_save_before     = SC_HOOK_HANDLE_INVALID;
    ScSubHandle  sub_wfiles_kv     = SC_SUB_HANDLE_INVALID;
    uint64_t     sub_sidecar       = SC_SIDECAR_SUB_INVALID;
    uint64_t     sub_wobj          = SC_WOBJ_SUB_INVALID;

    // Base directory override (for isolated Wine testing without touching host %LOCALAPPDATA%).
    std::wstring dir_override_w;

    // Spainter DDS tracking & DoS quotas.
    double                                   last_dds_poll_sec        = -10.0;
    std::unordered_map<uint32_t, KnownSheet> known_sheets;
    std::unordered_set<uint64_t>             inflight_blobs;
    std::unordered_map<uint32_t, PeerDdsQuota> peer_dds_quotas;
    std::unordered_map<uint64_t, uint32_t>   remote_hash_to_sheet;
    uint64_t                                 session_remote_dds_bytes = 0ull;
    uint64_t                                 write_burst_frame        = UINT64_MAX;
    uint32_t                                 writes_in_burst          = 0u;
    uint32_t                                 dds_published            = 0u;
    uint32_t                                 dds_received             = 0u;
    uint32_t                                 dds_rejected             = 0u;

    // Per-world files P2P transport state & per-session quotas.
    std::string                                     last_published_wfiles_manifest;
    std::unordered_map<std::string, AppliedWfile>   wfiles_target_entries;
    std::unordered_map<std::string, AppliedWfile>   wfiles_applied;
    std::unordered_set<std::string>                 inflight_wfiles;
    std::deque<WfileManifestEntry>                  wfiles_pending_queue;
    bool                                            pumping_wfiles       = false;
    uint32_t                                        wfiles_session_files = 0u;
    uint64_t                                        wfiles_session_bytes = 0ull;
    uint32_t                                        wfiles_uploaded      = 0u;
    uint32_t                                        wfiles_downloaded    = 0u;
    uint32_t                                        wfiles_rejected      = 0u;

    // Local posture tracking for 20 Hz puppet_set_local_ext.
    uint32_t local_posture_flags = 0u;
    float    local_alt_offset    = 0.0f;
    float    local_pitch         = 0.0f;
    float    local_speed         = 0.0f;
    bool     local_ext_pushed    = false;
    uint32_t pose_overrides      = 0u;

    // World objects cache.
    std::unordered_map<uint64_t, TrackedWorldObj> world_objs;
    uint32_t wobj_events = 0u;

    // EatDepth D3D9 coexistence telemetry.
    uint32_t d3d_resets_before = 0u;
    uint32_t d3d_resets_after  = 0u;
    uint32_t d3d_overlay_hits  = 0u;

    std::string last_probe;
};

ShimState g;

// -------------------------------------------------------------------------
// UTF-8/UTF-16 Helpers
// -------------------------------------------------------------------------

std::wstring utf8_to_wide(const char* utf8)
{
    if (!utf8 || !*utf8)
        return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (need <= 1)
        return {};
    std::wstring out(static_cast<size_t>(need - 1), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, out.data(), need);
    return out;
}

std::string wide_to_utf8(const std::wstring& w)
{
    if (w.empty())
        return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                                   nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), static_cast<int>(w.size()),
                        out.data(), need, nullptr, nullptr);
    return out;
}

bool is_hex_digit(wchar_t c, uint32_t& nibble) noexcept
{
    if (c >= L'0' && c <= L'9') {
        nibble = static_cast<uint32_t>(c - L'0');
        return true;
    }
    if (c >= L'a' && c <= L'f') {
        nibble = static_cast<uint32_t>(c - L'a' + 10);
        return true;
    }
    if (c >= L'A' && c <= L'F') {
        nibble = static_cast<uint32_t>(c - L'A' + 10);
        return true;
    }
    return false;
}

// -------------------------------------------------------------------------
// Security Validators (Paths, DDS Filenames, DDS Magic, World-File Allowlist)
// -------------------------------------------------------------------------

bool is_safe_base_dir_w(const std::wstring& dir)
{
    if (dir.empty() || dir.size() > 240u)
        return false;
    // Reject any ".." path traversal segment or NUL/control characters.
    for (wchar_t c : dir) {
        if (c < 0x20)
            return false;
    }
    size_t i = 0u;
    while (i < dir.size()) {
        while (i < dir.size() && (dir[i] == L'\\' || dir[i] == L'/'))
            ++i;
        size_t start = i;
        while (i < dir.size() && dir[i] != L'\\' && dir[i] != L'/')
            ++i;
        const size_t seg_len = i - start;
        if (seg_len == 2u && dir[start] == L'.' && dir[start + 1] == L'.')
            return false;
    }
    return true;
}

// Strict filename validator: MUST be exact "sheet_<8 hex digits>.dds" (18 chars, zero separators).
bool parse_strict_sheet_filename_w(const wchar_t* name, uint32_t& out_instance) noexcept
{
    if (!name)
        return false;
    const size_t len = wcslen(name);
    if (len != 18u)
        return false;
    static constexpr wchar_t kPrefix[6] = {L's', L'h', L'e', L'e', L't', L'_'};
    static constexpr wchar_t kSuffix[4] = {L'.', L'd', L'd', L's'};
    for (size_t i = 0u; i < 6u; ++i) {
        if (towlower(name[i]) != kPrefix[i])
            return false;
    }
    uint32_t val = 0u;
    for (size_t i = 0u; i < 8u; ++i) {
        uint32_t nib = 0u;
        if (!is_hex_digit(name[6u + i], nib))
            return false;
        val = (val << 4) | nib;
    }
    for (size_t i = 0u; i < 4u; ++i) {
        if (towlower(name[14u + i]) != kSuffix[i])
            return false;
    }
    if (val == 0u)
        return false;
    out_instance = val;
    return true;
}

std::wstring format_sheet_filename_w(uint32_t instance)
{
    wchar_t buf[32] = {};
    swprintf(buf, 32, L"sheet_%08X.dds", static_cast<unsigned>(instance));
    return std::wstring(buf);
}

bool is_valid_dds_payload(const uint8_t* data, size_t len) noexcept
{
    if (!data || len < kMinDdsBytes || len > SC_BLOB_MAX_BYTES)
        return false;
    if (data[0] != 'D' || data[1] != 'D' || data[2] != 'S' || data[3] != ' ')
        return false;
    const uint32_t hdr_size = read_u32_le(data + 4u);
    const uint32_t height   = read_u32_le(data + 12u);
    const uint32_t width    = read_u32_le(data + 16u);
    const uint32_t pf_size  = read_u32_le(data + 76u);
    if (hdr_size != kDdsHeaderSize)
        return false;
    if (height == 0u || height > kMaxDdsDimension)
        return false;
    if (width == 0u || width > kMaxDdsDimension)
        return false;
    if (pf_size != kDdsPixelFormatSize)
        return false;
    return true;
}

// -------------------------------------------------------------------------
// Filesystem Helpers (Bounded Reads & Atomic Writes)
// -------------------------------------------------------------------------

std::wstring resolve_sporeeat_dir_w()
{
    if (!g.dir_override_w.empty() && is_safe_base_dir_w(g.dir_override_w))
        return g.dir_override_w;

    wchar_t env_buf[512] = {};
    DWORD env_n = GetEnvironmentVariableW(L"SPORECOOP_COMPATHUB_SPOREEAT_DIR", env_buf, 512u);
    if (env_n > 0u && env_n < 512u) {
        std::wstring env_dir(env_buf, env_n);
        for (wchar_t& c : env_dir) {
            if (c == L'/')
                c = L'\\';
        }
        while (!env_dir.empty() && env_dir.back() == L'\\')
            env_dir.pop_back();
        if (is_safe_base_dir_w(env_dir))
            return env_dir;
    }

    wchar_t local_app[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, local_app)) && local_app[0] != L'\0') {
        std::wstring dir(local_app);
        while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
            dir.pop_back();
        return dir + L"\\SporeEat";
    }

    DWORD la_n = GetEnvironmentVariableW(L"LOCALAPPDATA", env_buf, 512u);
    if (la_n > 0u && la_n < 512u) {
        std::wstring dir(env_buf, la_n);
        while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/'))
            dir.pop_back();
        if (is_safe_base_dir_w(dir))
            return dir + L"\\SporeEat";
    }
    return {};
}

void ensure_dir_chain_w(const std::wstring& dir)
{
    if (dir.empty())
        return;
    for (size_t i = 0u; i < dir.size(); ++i) {
        if ((dir[i] == L'\\' || dir[i] == L'/') && i > 0u) {
            if (i == 2u && dir[1] == L':')
                continue;
            std::wstring sub = dir.substr(0u, i);
            CreateDirectoryW(sub.c_str(), nullptr);
        }
    }
    CreateDirectoryW(dir.c_str(), nullptr);
}

bool read_file_bounded_w(const std::wstring& path, size_t max_bytes,
                         std::vector<uint8_t>& out, uint64_t* out_mtime64 = nullptr)
{
    out.clear();
    HANDLE fh = CreateFileW(path.c_str(), GENERIC_READ,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE)
        return false;

    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(fh, &fsz) || fsz.QuadPart < 0 ||
        static_cast<uint64_t>(fsz.QuadPart) > static_cast<uint64_t>(max_bytes)) {
        CloseHandle(fh);
        return false;
    }

    if (out_mtime64) {
        FILETIME ft_write{};
        if (GetFileTime(fh, nullptr, nullptr, &ft_write)) {
            *out_mtime64 = (static_cast<uint64_t>(ft_write.dwHighDateTime) << 32) |
                           static_cast<uint64_t>(ft_write.dwLowDateTime);
        }
    }

    const size_t total = static_cast<size_t>(fsz.QuadPart);
    out.resize(total);
    size_t got = 0u;
    while (got < total) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(total - got, 1u << 20));
        DWORD rd = 0u;
        if (!ReadFile(fh, out.data() + got, chunk, &rd, nullptr) || rd == 0u) {
            CloseHandle(fh);
            out.clear();
            return false;
        }
        got += rd;
    }
    CloseHandle(fh);
    return true;
}

bool write_file_atomic_w(const std::wstring& dst, const uint8_t* data, size_t len,
                         uint64_t* out_mtime64 = nullptr)
{
    if (dst.empty() || (len > 0u && !data))
        return false;

    const size_t slash = dst.find_last_of(L"\\/");
    if (slash != std::wstring::npos && slash > 0u)
        ensure_dir_chain_w(dst.substr(0u, slash));

    const std::wstring tmp = dst + L".tmp";
    HANDLE fh = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0u, nullptr,
                            CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (fh == INVALID_HANDLE_VALUE)
        return false;

    size_t written = 0u;
    while (written < len) {
        DWORD chunk = static_cast<DWORD>(std::min<size_t>(len - written, 1u << 20));
        DWORD wr = 0u;
        if (!WriteFile(fh, data + written, chunk, &wr, nullptr) || wr == 0u) {
            CloseHandle(fh);
            DeleteFileW(tmp.c_str());
            return false;
        }
        written += wr;
    }

    FlushFileBuffers(fh);
    CloseHandle(fh);

    if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        if (!MoveFileExW(tmp.c_str(), dst.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            DeleteFileW(tmp.c_str());
            return false;
        }
    }
    if (out_mtime64) {
        *out_mtime64 = 0ull;
        WIN32_FILE_ATTRIBUTE_DATA fad{};
        if (GetFileAttributesExW(dst.c_str(), GetFileExInfoStandard, &fad)) {
            *out_mtime64 = (static_cast<uint64_t>(fad.ftLastWriteTime.dwHighDateTime) << 32) |
                           static_cast<uint64_t>(fad.ftLastWriteTime.dwLowDateTime);
        }
    }
    return true;
}

void update_diag(CompatHubRuntime& rt)
{
    char buf[256] = {};
    std::snprintf(
        buf, sizeof(buf),
        "dds=%u/%u/%u wfile=%u/%u/%u pose=%u(0x%X) wobj=%zu(%u) d3d=%u/%u%s%s",
        static_cast<unsigned>(g.dds_published),
        static_cast<unsigned>(g.dds_received),
        static_cast<unsigned>(g.dds_rejected),
        static_cast<unsigned>(g.wfiles_uploaded),
        static_cast<unsigned>(g.wfiles_downloaded),
        static_cast<unsigned>(g.wfiles_rejected),
        static_cast<unsigned>(g.pose_overrides),
        static_cast<unsigned>(g.local_posture_flags),
        g.world_objs.size(),
        static_cast<unsigned>(g.wobj_events),
        static_cast<unsigned>(g.d3d_resets_before),
        static_cast<unsigned>(g.d3d_resets_after),
        g.last_probe.empty() ? "" : " probe=",
        g.last_probe.empty() ? "" : g.last_probe.c_str());
    rt.diag_sporeeat = buf;
    rt.notify_diag_changed();
}

// -------------------------------------------------------------------------
// Spainter DDS Texture Sheet Sync
// -------------------------------------------------------------------------

struct BlobFetchCtx {
    uint32_t generation     = 0u;
    uint32_t sheet_instance = 0u;
    uint64_t blob_hash64    = 0ull;
    uint32_t source_peer    = SC_PEER_INVALID;
};

void refresh_write_burst_window(CompatHubRuntime& rt)
{
    if (rt.ready() && SC_SDK_HAS(rt.api, frame_index)) {
        const uint64_t f = rt.api->frame_index();
        if (f != g.write_burst_frame) {
            g.write_burst_frame = f;
            g.writes_in_burst = 0u;
        }
    }
}

bool is_hash_bound_to_other_sheet(uint64_t blob_hash64, uint32_t sheet_instance)
{
    auto hit = g.remote_hash_to_sheet.find(blob_hash64);
    if (hit != g.remote_hash_to_sheet.end() && hit->second != sheet_instance)
        return true;
    for (const auto& [inst, ks] : g.known_sheets) {
        if (ks.blob_hash64 == blob_hash64 && inst != sheet_instance)
            return true;
    }
    return false;
}

void release_uncommitted_remote_hash(uint64_t blob_hash64, uint32_t sheet_instance)
{
    auto hit = g.remote_hash_to_sheet.find(blob_hash64);
    if (hit == g.remote_hash_to_sheet.end() || hit->second != sheet_instance)
        return;
    for (const auto& [inst, ks] : g.known_sheets) {
        if (inst == sheet_instance && ks.blob_hash64 == blob_hash64)
            return;
    }
    g.remote_hash_to_sheet.erase(hit);
}

void reset_remote_dds_session_state(bool clear_session_pub = false)
{
    g.peer_dds_quotas.clear();
    g.remote_hash_to_sheet.clear();
    g.session_remote_dds_bytes = 0ull;
    g.writes_in_burst = 0u;
    g.write_burst_frame = UINT64_MAX;
    for (auto& [inst, ks] : g.known_sheets) {
        (void)inst;
        dds_reset_session_provenance(ks, clear_session_pub);
    }
}

void reset_remote_wfiles_session_state()
{
    g.last_published_wfiles_manifest.clear();
    g.wfiles_target_entries.clear();
    g.wfiles_applied.clear();
    g.inflight_wfiles.clear();
    g.wfiles_pending_queue.clear();
    g.pumping_wfiles = false;
    g.wfiles_session_files = 0u;
    g.wfiles_session_bytes = 0ull;
}

void SC_CDECL destroy_blob_fetch_ctx(void* user)
{
    delete static_cast<BlobFetchCtx*>(user);
}

void SC_CDECL on_dds_blob_received(void* user, uint64_t blob_hash64, int32_t status,
                                   uint32_t /*received_bytes*/, uint32_t total_bytes,
                                   const uint8_t* data)
{
    auto* ctx = static_cast<BlobFetchCtx*>(user);
    if (!ctx)
        return;
    if (status == SC_BLOB_PROGRESS)
        return;

    if (!g.alive || ctx->generation != g.generation || !g.active_dds ||
        !g.rt || !g.rt->active() || !g.rt->in_session) {
        return;
    }

    g.inflight_blobs.erase(blob_hash64);

    CompatHubRuntime& rt = *g.rt;
    if (status != SC_BLOB_OK) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: blob_request failed for sheet_%08X.dds hash=%016llX status=%d",
                        static_cast<unsigned>(ctx->sheet_instance),
                        static_cast<unsigned long long>(blob_hash64),
                        static_cast<int>(status));
        }
        update_diag(rt);
        return;
    }

    if (!is_valid_dds_payload(data, total_bytes)) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        g.dds_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: rejected invalid DDS blob for sheet_%08X.dds (%u B)",
                        static_cast<unsigned>(ctx->sheet_instance),
                        static_cast<unsigned>(total_bytes));
        }
        update_diag(rt);
        return;
    }

    const uint32_t quota_peer = ctx->source_peer;
    auto existing = g.known_sheets.find(ctx->sheet_instance);
    if (existing != g.known_sheets.end()) {
        if (existing->second.local_authored && existing->second.blob_hash64 != blob_hash64) {
            release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
            g.dds_rejected++;
            if (SC_SDK_HAS(rt.api, log)) {
                rt.api->log(rt.self, SC_LOG_WARN,
                            "compathub.sporeeat: blocked remote overwrite of local sheet_%08X.dds (peer=%u)",
                            static_cast<unsigned>(ctx->sheet_instance),
                            static_cast<unsigned>(quota_peer));
            }
            update_diag(rt);
            return;
        }
        if (existing->second.owner_peer != SC_PEER_INVALID &&
            existing->second.owner_peer != quota_peer &&
            quota_peer != SC_PEER_HOST) {
            release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
            g.dds_rejected++;
            update_diag(rt);
            return;
        }
    } else if (g.known_sheets.size() >= kMaxKnownSheets) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    if (is_hash_bound_to_other_sheet(blob_hash64, ctx->sheet_instance)) {
        g.dds_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: rejected remapped DDS hash=%016llX onto sheet_%08X.dds (peer=%u)",
                        static_cast<unsigned long long>(blob_hash64),
                        static_cast<unsigned>(ctx->sheet_instance),
                        static_cast<unsigned>(quota_peer));
        }
        update_diag(rt);
        return;
    }

    PeerDdsQuota& pq = g.peer_dds_quotas[quota_peer];
    if (pq.sheets_written + 1u > kMaxRemoteDdsPerPeer ||
        pq.bytes_written + static_cast<uint64_t>(total_bytes) > kMaxRemoteDdsBytesPerPeer ||
        g.session_remote_dds_bytes + static_cast<uint64_t>(total_bytes) > kMaxRemoteDdsBytesSession) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        g.dds_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: DDS receive quota exceeded for peer=%u (sheets=%u, peer_B=%llu, sess_B=%llu)",
                        static_cast<unsigned>(quota_peer),
                        static_cast<unsigned>(pq.sheets_written),
                        static_cast<unsigned long long>(pq.bytes_written),
                        static_cast<unsigned long long>(g.session_remote_dds_bytes));
        }
        update_diag(rt);
        return;
    }

    refresh_write_burst_window(rt);
    if (g.writes_in_burst >= kMaxRemoteDdsWritesPerBurst) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty()) {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        return;
    }
    const std::wstring dst = base + L"\\dibujos\\" + format_sheet_filename_w(ctx->sheet_instance);
    uint64_t mtime64 = 0ull;
    if (write_file_atomic_w(dst, data, total_bytes, &mtime64)) {
        g.writes_in_burst++;
        pq.sheets_written++;
        pq.bytes_written += static_cast<uint64_t>(total_bytes);
        g.session_remote_dds_bytes += static_cast<uint64_t>(total_bytes);
        g.remote_hash_to_sheet[blob_hash64] = ctx->sheet_instance;

        KnownSheet& ks = g.known_sheets[ctx->sheet_instance];
        ks.blob_hash64 = blob_hash64;
        ks.last_write64 = mtime64;
        ks.size_bytes = total_bytes;
        ks.owner_peer = quota_peer;
        ks.published_session_gen = g.dds_session_gen;
        ks.published = true;
        ks.rejected = false;
        ks.local_authored = false;
        g.dds_received++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO,
                        "compathub.sporeeat: wrote Spainter sheet_%08X.dds (%u B, hash=%016llX, peer=%u)",
                        static_cast<unsigned>(ctx->sheet_instance),
                        static_cast<unsigned>(total_bytes),
                        static_cast<unsigned long long>(blob_hash64),
                        static_cast<unsigned>(quota_peer));
        }
    } else {
        release_uncommitted_remote_hash(blob_hash64, ctx->sheet_instance);
        g.dds_rejected++;
    }
    update_diag(rt);
}

bool publish_sheet_file(CompatHubRuntime& rt, uint32_t sheet_instance,
                        const ScResourceKey& creation_key, bool announce_net,
                        uint64_t* out_hash = nullptr)
{
    if (!rt.ready() || sheet_instance == 0u || !SC_SDK_HAS(rt.api, blob_publish))
        return false;
    if (g.known_sheets.count(sheet_instance) == 0u && g.known_sheets.size() >= kMaxKnownSheets)
        return false;

    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty())
        return false;

    const std::wstring path = base + L"\\dibujos\\" + format_sheet_filename_w(sheet_instance);
    std::vector<uint8_t> bytes;
    uint64_t mtime64 = 0ull;
    if (!read_file_bounded_w(path, SC_BLOB_MAX_BYTES, bytes, &mtime64))
        return false;

    if (!is_valid_dds_payload(bytes.data(), bytes.size())) {
        KnownSheet& ks = g.known_sheets[sheet_instance];
        ks.blob_hash64 = 0ull;
        ks.last_write64 = mtime64;
        ks.size_bytes = static_cast<uint32_t>(bytes.size());
        ks.published = false;
        ks.rejected = true;
        g.dds_rejected++;
        update_diag(rt);
        return false;
    }

    uint64_t blob_hash64 = 0ull;
    const int32_t pub_rc = rt.api->blob_publish(
        rt.self, bytes.data(), static_cast<uint32_t>(bytes.size()), 0u, &blob_hash64);
    if (pub_rc != SC_OK || blob_hash64 == 0ull)
        return false;

    if (out_hash)
        *out_hash = blob_hash64;

    KnownSheet& ks = g.known_sheets[sheet_instance];
    ks.blob_hash64 = blob_hash64;
    ks.last_write64 = mtime64;
    ks.size_bytes = static_cast<uint32_t>(bytes.size());
    ks.owner_peer = rt.local_peer_id;
    ks.published_session_gen = rt.in_session ? g.dds_session_gen : 0u;
    ks.published = true;
    ks.rejected = false;
    ks.local_authored = true;
    g.dds_published++;

    if (SC_SDK_HAS(rt.api, creation_sidecar_set)) {
        uint8_t meta[kSpntSidecarSize] = {};
        std::memcpy(meta, kSpntMagic, 4u);
        write_u32_le(meta + 4u, sheet_instance);
        write_u32_le(meta + 8u, static_cast<uint32_t>(bytes.size()));
        rt.api->creation_sidecar_set(rt.self, &creation_key, blob_hash64, meta, kSpntSidecarSize);
    }

    if (announce_net && rt.in_session) {
        uint8_t pkt[kSpntNetSize] = {};
        std::memcpy(pkt, kSpntMagic, 4u);
        write_u32_le(pkt + 4u, sheet_instance);
        write_u64_le(pkt + 8u, blob_hash64);
        if (rt.is_host)
            rt.broadcast(OP_SPOREEAT_DDS_ANNOUNCE, pkt, kSpntNetSize, SC_NET_SEND_RELIABLE);
        else
            rt.send_to_host(OP_SPOREEAT_DDS_ANNOUNCE, pkt, kSpntNetSize, SC_NET_SEND_RELIABLE);
    }

    if (SC_SDK_HAS(rt.api, log)) {
        rt.api->log(rt.self, SC_LOG_INFO,
                    "compathub.sporeeat: published sheet_%08X.dds (%zu B, hash=%016llX)",
                    static_cast<unsigned>(sheet_instance), bytes.size(),
                    static_cast<unsigned long long>(blob_hash64));
    }
    update_diag(rt);
    return true;
}

void request_sheet_if_needed(CompatHubRuntime& rt, uint32_t sheet_instance,
                             uint64_t blob_hash64, uint32_t owner_peer)
{
    if (!g.active_dds || !rt.active() || !rt.in_session || sheet_instance == 0u || blob_hash64 == 0ull)
        return;
    if (!SC_SDK_HAS(rt.api, blob_request))
        return;

    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty())
        return;
    const std::wstring dst = base + L"\\dibujos\\" + format_sheet_filename_w(sheet_instance);
    const bool file_exists = (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES);

    uint32_t target_peer = SC_PEER_HOST;
    if (owner_peer != SC_PEER_INVALID && owner_peer != rt.local_peer_id)
        target_peer = owner_peer;
    else if (rt.is_host && owner_peer == rt.local_peer_id)
        target_peer = SC_PEER_HOST; // local cache hit path when already published locally
    const uint32_t quota_peer = target_peer;

    auto it = g.known_sheets.find(sheet_instance);
    if (it != g.known_sheets.end()) {
        if (file_exists && it->second.blob_hash64 == blob_hash64)
            return;
        if (it->second.local_authored) {
            g.dds_rejected++;
            if (SC_SDK_HAS(rt.api, log)) {
                rt.api->log(rt.self, SC_LOG_WARN,
                            "compathub.sporeeat: rejected remote overwrite of local sheet_%08X.dds (peer=%u)",
                            static_cast<unsigned>(sheet_instance),
                            static_cast<unsigned>(quota_peer));
            }
            update_diag(rt);
            return;
        }
        if (it->second.owner_peer != SC_PEER_INVALID &&
            it->second.owner_peer != quota_peer &&
            quota_peer != SC_PEER_HOST) {
            g.dds_rejected++;
            update_diag(rt);
            return;
        }
    } else if (g.known_sheets.size() >= kMaxKnownSheets) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    if (is_hash_bound_to_other_sheet(blob_hash64, sheet_instance)) {
        g.dds_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: rejected remapped DDS hash=%016llX onto sheet_%08X.dds (peer=%u)",
                        static_cast<unsigned long long>(blob_hash64),
                        static_cast<unsigned>(sheet_instance),
                        static_cast<unsigned>(quota_peer));
        }
        update_diag(rt);
        return;
    }

    if (g.inflight_blobs.find(blob_hash64) != g.inflight_blobs.end())
        return;
    if (g.inflight_blobs.size() >= kMaxInflightBlobs) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    auto pq_it = g.peer_dds_quotas.find(quota_peer);
    if (pq_it != g.peer_dds_quotas.end() &&
        (pq_it->second.sheets_written >= kMaxRemoteDdsPerPeer ||
         pq_it->second.bytes_written >= kMaxRemoteDdsBytesPerPeer)) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }
    if (g.session_remote_dds_bytes >= kMaxRemoteDdsBytesSession) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    refresh_write_burst_window(rt);
    if (g.writes_in_burst >= kMaxRemoteDdsWritesPerBurst) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    if (g.remote_hash_to_sheet.count(blob_hash64) == 0u &&
        g.remote_hash_to_sheet.size() >= kMaxKnownSheets) {
        g.dds_rejected++;
        update_diag(rt);
        return;
    }

    g.remote_hash_to_sheet.emplace(blob_hash64, sheet_instance);
    g.inflight_blobs.insert(blob_hash64);
    auto* ctx = new BlobFetchCtx{g.generation, sheet_instance, blob_hash64, quota_peer};
    const int32_t rc = rt.api->blob_request(
        rt.self, target_peer, blob_hash64, &on_dds_blob_received, ctx, &destroy_blob_fetch_ctx);
    if (rc != SC_OK) {
        g.inflight_blobs.erase(blob_hash64);
        release_uncommitted_remote_hash(blob_hash64, sheet_instance);
        delete ctx;
    }
}

void poll_dibujos_dir(CompatHubRuntime& rt, bool announce_net, bool session_join_burst = false)
{
    if (!g.active_dds || !rt.active())
        return;
    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty())
        return;

    const std::wstring pattern = base + L"\\dibujos\\sheet_*.dds";
    WIN32_FIND_DATAW fd{};
    HANDLE fh = FindFirstFileW(pattern.c_str(), &fd);
    if (fh == INVALID_HANDLE_VALUE)
        return;

    const size_t max_publish = session_join_burst
                                   ? static_cast<size_t>(kMaxRemoteDdsPerPeer)
                                   : kMaxDdsPublishPerTick;
    size_t scanned = 0u;
    size_t processed_this_tick = 0u;
    do {
        if (scanned >= kMaxDdsScanFiles || processed_this_tick >= max_publish)
            break;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        ++scanned;

        uint32_t inst = 0u;
        if (!parse_strict_sheet_filename_w(fd.cFileName, inst))
            continue;

        const uint64_t fsize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
        if (fsize < kMinDdsBytes || fsize > SC_BLOB_MAX_BYTES)
            continue;

        const uint64_t mtime64 = (static_cast<uint64_t>(fd.ftLastWriteTime.dwHighDateTime) << 32) |
                                 static_cast<uint64_t>(fd.ftLastWriteTime.dwLowDateTime);
        auto it = g.known_sheets.find(inst);
        if (it != g.known_sheets.end() &&
            !dds_sheet_needs_publish(it->second, mtime64, static_cast<uint32_t>(fsize),
                                     rt.in_session, g.dds_session_gen)) {
            continue;
        }
        if (it == g.known_sheets.end() && g.known_sheets.size() >= kMaxKnownSheets)
            break;

        ++processed_this_tick;
        ScResourceKey ck{inst, kSpainterCreationType, kSpainterCreationGroup};
        publish_sheet_file(rt, inst, ck, announce_net);
    } while (FindNextFileW(fh, &fd));
    FindClose(fh);
}

void SC_CDECL on_creation_sidecar(void* /*user*/, const ScCreationSidecarInfo* info,
                                  const uint8_t* meta_bytes, uint32_t meta_len)
{
    if (!g.alive || !g.active_dds || !g.rt || !info)
        return;
    if (!meta_bytes || meta_len < kSpntSidecarSize)
        return;
    if (std::memcmp(meta_bytes, kSpntMagic, 4u) != 0)
        return;
    if (info->blob_hash64 == 0ull)
        return;

    uint32_t sheet_inst = read_u32_le(meta_bytes + 4u);
    if (sheet_inst == 0u)
        sheet_inst = info->creation_key.instance;
    if (sheet_inst == 0u)
        return;

    request_sheet_if_needed(*g.rt, sheet_inst, info->blob_hash64, info->owner_peer);
}

ScHookResult SC_CDECL on_creation_serialize(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_dds || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCreationSerialize*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCreationSerialize))
        return SC_HOOK_CONTINUE;
    if (ev->direction == 0u && ev->creation_key.instance != 0u)
        publish_sheet_file(*g.rt, ev->creation_key.instance, ev->creation_key, true);
    return SC_HOOK_CONTINUE;
}

// -------------------------------------------------------------------------
// Per-World SporeEat File Transport (Host blob_publish + sync_kv -> Guest blob_request)
// -------------------------------------------------------------------------

struct WfileFetchCtx {
    uint32_t    generation    = 0u;
    std::string wf_key;
    uint64_t    blob_hash64   = 0ull;
    uint32_t    expected_size = 0u;
};

void SC_CDECL destroy_wfile_fetch_ctx(void* user)
{
    delete static_cast<WfileFetchCtx*>(user);
}

void write_guest_local_se_manifest(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, world_file_put))
        return;
    std::vector<std::string> keys;
    keys.reserve(g.wfiles_applied.size());
    for (const auto& [k, _] : g.wfiles_applied)
        keys.push_back(k);
    std::sort(keys.begin(), keys.end());
    if (keys.empty()) {
        if (SC_SDK_HAS(rt.api, world_file_delete))
            rt.api->world_file_delete(rt.self, "se_manifest");
        return;
    }
    std::string manifest;
    for (const auto& k : keys) {
        manifest += k;
        manifest.push_back('\n');
    }
    rt.api->world_file_put(rt.self, "se_manifest",
                           reinterpret_cast<const uint8_t*>(manifest.data()),
                           static_cast<uint32_t>(manifest.size()));
}

void pump_wfile_fetch_queue(CompatHubRuntime& rt);

void SC_CDECL on_wfile_blob_received(void* user, uint64_t blob_hash64, int32_t status,
                                     uint32_t /*received_bytes*/, uint32_t total_bytes,
                                     const uint8_t* data)
{
    auto* ctx = static_cast<WfileFetchCtx*>(user);
    if (!ctx)
        return;
    if (status == SC_BLOB_PROGRESS)
        return;

    if (!g.alive || ctx->generation != g.wfiles_generation || !g.active_wfiles ||
        !g.rt || !g.rt->active() || !g.rt->in_session || g.rt->is_host) {
        return;
    }

    g.inflight_wfiles.erase(ctx->wf_key);
    CompatHubRuntime& rt = *g.rt;

    bool accepted = false;
    if (status != SC_BLOB_OK) {
        g.wfiles_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: world-file blob_request failed for '%s' hash=%016llX status=%d",
                        ctx->wf_key.c_str(),
                        static_cast<unsigned long long>(blob_hash64),
                        static_cast<int>(status));
        }
    } else if (!data || total_bytes == 0u || total_bytes > SC_WORLD_FILE_MAX_BYTES ||
               total_bytes != ctx->expected_size || blob_hash64 != ctx->blob_hash64) {
        g.wfiles_rejected++;
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub.sporeeat: rejected world-file blob '%s' (got=%u B, expected=%u B)",
                        ctx->wf_key.c_str(),
                        static_cast<unsigned>(total_bytes),
                        static_cast<unsigned>(ctx->expected_size));
        }
    } else {
        auto tit = g.wfiles_target_entries.find(ctx->wf_key);
        bool in_saves = false;
        std::string fname;
        if (tit == g.wfiles_target_entries.end() ||
            tit->second.blob_hash64 != blob_hash64 ||
            tit->second.size_bytes != total_bytes) {
            // Superseded by a newer manifest while in flight; drop quietly.
        } else if (!parse_world_file_key(ctx->wf_key, in_saves, fname)) {
            g.wfiles_rejected++;
        } else if (g.wfiles_session_files + 1u > kMaxWorldFiles ||
                   g.wfiles_session_bytes + static_cast<uint64_t>(total_bytes) > kMaxWorldFilesSessionBytes) {
            g.wfiles_rejected++;
            if (SC_SDK_HAS(rt.api, log)) {
                rt.api->log(rt.self, SC_LOG_WARN,
                            "compathub.sporeeat: world-file session quota exceeded (files=%u, bytes=%llu)",
                            static_cast<unsigned>(g.wfiles_session_files),
                            static_cast<unsigned long long>(g.wfiles_session_bytes));
            }
        } else {
            const std::wstring base = resolve_sporeeat_dir_w();
            if (!base.empty()) {
                const std::wstring dst = base + (in_saves ? L"\\saves\\" : L"\\") + utf8_to_wide(fname.c_str());
                const bool persisted =
                    !SC_SDK_HAS(rt.api, world_file_put) ||
                    rt.api->world_file_put(rt.self, ctx->wf_key.c_str(), data, total_bytes) == SC_OK;
                const bool written = write_file_atomic_w(dst, data, total_bytes);
                if (persisted && written) {
                    g.wfiles_applied[ctx->wf_key] = AppliedWfile{blob_hash64, total_bytes};
                    g.wfiles_session_files++;
                    g.wfiles_session_bytes += static_cast<uint64_t>(total_bytes);
                    g.wfiles_downloaded++;
                    write_guest_local_se_manifest(rt);
                    accepted = true;
                    if (SC_SDK_HAS(rt.api, log)) {
                        rt.api->log(rt.self, SC_LOG_INFO,
                                    "compathub.sporeeat: synced world file '%s' (%u B, hash=%016llX)",
                                    ctx->wf_key.c_str(),
                                    static_cast<unsigned>(total_bytes),
                                    static_cast<unsigned long long>(blob_hash64));
                    }
                } else {
                    g.wfiles_rejected++;
                }
            }
        }
    }

    (void)accepted;
    update_diag(rt);
    pump_wfile_fetch_queue(rt);
}

void pump_wfile_fetch_queue(CompatHubRuntime& rt)
{
    if (g.pumping_wfiles || !g.alive || !g.active_wfiles || !rt.active() || !rt.in_session || rt.is_host)
        return;
    if (!SC_SDK_HAS(rt.api, blob_request))
        return;

    g.pumping_wfiles = true;
    while (!g.wfiles_pending_queue.empty() && g.inflight_wfiles.size() < kMaxInflightWfileBlobs) {
        if (!g.alive || !g.active_wfiles || !rt.active() || !rt.in_session || rt.is_host)
            break;

        WfileManifestEntry next = std::move(g.wfiles_pending_queue.front());
        g.wfiles_pending_queue.pop_front();

        if (g.inflight_wfiles.count(next.key) != 0u)
            continue;
        auto tit = g.wfiles_target_entries.find(next.key);
        if (tit == g.wfiles_target_entries.end() ||
            tit->second.blob_hash64 != next.blob_hash64 ||
            tit->second.size_bytes != next.size_bytes) {
            continue;
        }
        if (g.wfiles_session_files + 1u > kMaxWorldFiles ||
            g.wfiles_session_bytes + static_cast<uint64_t>(next.size_bytes) > kMaxWorldFilesSessionBytes) {
            g.wfiles_rejected++;
            continue;
        }

        const uint32_t gen_before = g.wfiles_generation;
        const std::string key_copy = next.key;
        g.inflight_wfiles.insert(key_copy);
        auto* ctx = new WfileFetchCtx{gen_before, next.key, next.blob_hash64, next.size_bytes};
        const int32_t rc = rt.api->blob_request(
            rt.self, SC_PEER_HOST, next.blob_hash64, &on_wfile_blob_received, ctx, &destroy_wfile_fetch_ctx);
        if (rc != SC_OK) {
            g.inflight_wfiles.erase(key_copy);
            delete ctx;
            g.wfiles_rejected++;
        }
    }
    g.pumping_wfiles = false;
    update_diag(rt);
}

void apply_wfiles_manifest(CompatHubRuntime& rt, std::string_view raw)
{
    if (!g.alive || !g.active_wfiles || !rt.active() || !rt.in_session || rt.is_host)
        return;
    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty())
        return;

    std::vector<WfileManifestEntry> entries;
    size_t rejected = 0u;
    parse_wfiles_manifest(raw, entries, &rejected);
    if (rejected > 0u)
        g.wfiles_rejected += static_cast<uint32_t>(rejected);

    g.wfiles_target_entries.clear();
    g.wfiles_pending_queue.clear();

    for (const auto& e : entries) {
        g.wfiles_target_entries[e.key] = AppliedWfile{e.blob_hash64, e.size_bytes};

        bool in_saves = false;
        std::string fname;
        if (!parse_world_file_key(e.key, in_saves, fname)) {
            g.wfiles_rejected++;
            continue;
        }
        const std::wstring dst = base + (in_saves ? L"\\saves\\" : L"\\") + utf8_to_wide(fname.c_str());
        const bool file_exists = (GetFileAttributesW(dst.c_str()) != INVALID_FILE_ATTRIBUTES);

        auto ait = g.wfiles_applied.find(e.key);
        if (ait != g.wfiles_applied.end() &&
            ait->second.blob_hash64 == e.blob_hash64 &&
            ait->second.size_bytes == e.size_bytes &&
            file_exists) {
            continue;
        }

        if (e.size_bytes == 0u && e.blob_hash64 == 0ull) {
            if (g.wfiles_session_files + 1u > kMaxWorldFiles) {
                g.wfiles_rejected++;
                continue;
            }
            const bool persisted =
                !SC_SDK_HAS(rt.api, world_file_put) ||
                rt.api->world_file_put(rt.self, e.key.c_str(), nullptr, 0u) == SC_OK;
            if (persisted && write_file_atomic_w(dst, nullptr, 0u)) {
                g.wfiles_applied[e.key] = AppliedWfile{0ull, 0u};
                g.wfiles_session_files++;
                g.wfiles_downloaded++;
                write_guest_local_se_manifest(rt);
            } else {
                g.wfiles_rejected++;
            }
            continue;
        }

        if (g.inflight_wfiles.count(e.key) == 0u)
            g.wfiles_pending_queue.push_back(e);
    }

    pump_wfile_fetch_queue(rt);
    update_diag(rt);
}

void pull_wfiles_manifest_from_kv(CompatHubRuntime& rt)
{
    if (!g.alive || !g.active_wfiles || !rt.active() || !rt.in_session || rt.is_host)
        return;
    if (!SC_SDK_HAS(rt.api, sync_kv_get))
        return;

    uint32_t needed = 0u;
    char probe[2048] = {};
    const int32_t rc = rt.api->sync_kv_get(
        rt.self, kWfilesSyncKvKey, probe, static_cast<uint32_t>(sizeof(probe)), &needed);
    if (rc == SC_OK) {
        if (needed > 0u)
            apply_wfiles_manifest(rt, std::string_view(probe, needed));
        return;
    }
    if (rc == SC_ERR_BUFFER_TOO_SMALL && needed > 0u && needed <= 65535u) {
        std::string buf(needed, '\0');
        uint32_t got = 0u;
        if (rt.api->sync_kv_get(rt.self, kWfilesSyncKvKey, buf.data(), needed, &got) == SC_OK && got > 0u)
            apply_wfiles_manifest(rt, std::string_view(buf.data(), got));
    }
}

void SC_CDECL on_wfiles_sync_kv(void* /*user*/, const char* key, const uint8_t* data,
                                uint32_t len, uint32_t /*seq*/)
{
    if (!g.alive || !g.rt || !g.rt->active() || !g.active_wfiles ||
        !g.rt->in_session || g.rt->is_host) {
        return;
    }
    if (!key || std::strcmp(key, kWfilesSyncKvKey) != 0)
        return;
    std::string_view raw;
    if (data && len > 0u)
        raw = std::string_view(reinterpret_cast<const char*>(data), len);
    apply_wfiles_manifest(*g.rt, raw);
}

void mirror_world_files_upload(CompatHubRuntime& rt, bool force_sync_kv = false)
{
    if (!g.active_wfiles || !rt.ready() || !rt.authoritative() || !SC_SDK_HAS(rt.api, world_file_put))
        return;
    const std::wstring base = resolve_sporeeat_dir_w();
    if (base.empty())
        return;

    struct FoundWfile {
        std::string  wf_key;
        std::wstring full_path;
        uint32_t     size_bytes = 0u;
    };
    std::vector<FoundWfile> found;
    auto scan_dir = [&](const std::wstring& dir, bool in_saves) {
        WIN32_FIND_DATAW fd{};
        HANDLE fh = FindFirstFileW((dir + L"\\*").c_str(), &fd);
        if (fh == INVALID_HANDLE_VALUE)
            return;
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            const uint64_t fsize = (static_cast<uint64_t>(fd.nFileSizeHigh) << 32) | fd.nFileSizeLow;
            if (fsize > SC_WORLD_FILE_MAX_BYTES)
                continue;
            const std::string fname = wide_to_utf8(fd.cFileName);
            std::string wf_key;
            if (!make_world_file_key(in_saves, fname, wf_key))
                continue;
            found.push_back(FoundWfile{std::move(wf_key), dir + L"\\" + fd.cFileName, static_cast<uint32_t>(fsize)});
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    };

    scan_dir(base, false);
    scan_dir(base + L"\\saves", true);
    std::sort(found.begin(), found.end(), [](const FoundWfile& a, const FoundWfile& b) {
        return a.wf_key < b.wf_key;
    });

    std::vector<std::string> local_manifest_keys;
    std::vector<WfileManifestEntry> transport_entries;
    uint64_t cumulative_bytes = 0u;

    for (const auto& item : found) {
        if (local_manifest_keys.size() >= kMaxWorldFiles)
            break;
        if (cumulative_bytes + static_cast<uint64_t>(item.size_bytes) > kMaxWorldFilesSessionBytes)
            continue;

        std::vector<uint8_t> data;
        if (!read_file_bounded_w(item.full_path, SC_WORLD_FILE_MAX_BYTES, data))
            continue;
        if (cumulative_bytes + static_cast<uint64_t>(data.size()) > kMaxWorldFilesSessionBytes)
            continue;

        if (rt.api->world_file_put(rt.self, item.wf_key.c_str(),
                                   data.empty() ? nullptr : data.data(),
                                   static_cast<uint32_t>(data.size())) != SC_OK) {
            continue;
        }
        local_manifest_keys.push_back(item.wf_key);
        cumulative_bytes += static_cast<uint64_t>(data.size());
        g.wfiles_uploaded++;

        if (data.empty()) {
            transport_entries.push_back(WfileManifestEntry{item.wf_key, 0ull, 0u});
        } else if (SC_SDK_HAS(rt.api, blob_publish)) {
            uint64_t blob_hash64 = 0ull;
            const int32_t pub_rc = rt.api->blob_publish(
                rt.self, data.data(), static_cast<uint32_t>(data.size()), 0u, &blob_hash64);
            if (pub_rc == SC_OK && blob_hash64 != 0ull)
                transport_entries.push_back(WfileManifestEntry{item.wf_key, blob_hash64, static_cast<uint32_t>(data.size())});
        }
    }

    if (!local_manifest_keys.empty()) {
        std::string manifest;
        for (const auto& k : local_manifest_keys) {
            manifest += k;
            manifest.push_back('\n');
        }
        rt.api->world_file_put(rt.self, "se_manifest",
                               reinterpret_cast<const uint8_t*>(manifest.data()),
                               static_cast<uint32_t>(manifest.size()));
    } else if (SC_SDK_HAS(rt.api, world_file_delete)) {
        rt.api->world_file_delete(rt.self, "se_manifest");
    }

    const std::string encoded = encode_wfiles_manifest(transport_entries);
    if (SC_SDK_HAS(rt.api, sync_kv_set) && (force_sync_kv || encoded != g.last_published_wfiles_manifest)) {
        if (rt.api->sync_kv_set(rt.self, kWfilesSyncKvKey,
                                encoded.empty() ? nullptr : encoded.data(),
                                static_cast<uint32_t>(encoded.size())) == SC_OK) {
            g.last_published_wfiles_manifest = encoded;
        }
    }

    update_diag(rt);
}

ScHookResult SC_CDECL on_save_before(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_wfiles || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvSaveBefore*>(raw_ev);
    if (ev->struct_size >= sizeof(ScEvSaveBefore) && (ev->is_host != 0u || g.rt->is_solo))
        mirror_world_files_upload(*g.rt, false);
    return SC_HOOK_CONTINUE;
}

// -------------------------------------------------------------------------
// Puppet Pose Sync (Dive / 3 Flight Styles / Sleep / Emote / Grab)
// -------------------------------------------------------------------------

void push_local_posture(CompatHubRuntime& rt, uint32_t flags, float alt_offset, float pitch, float speed)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, puppet_set_local_ext))
        return;

    const float safe_alt = std::isfinite(alt_offset) ? std::clamp(alt_offset, kMinAltOffset, kMaxAltOffset) : 0.0f;
    const float safe_pitch = std::isfinite(pitch) ? std::clamp(pitch, -3.14159f, 3.14159f) : 0.0f;
    const float safe_speed = std::isfinite(speed) ? std::clamp(speed, 0.0f, 200.0f) : 0.0f;

    const bool changed = !g.local_ext_pushed ||
                         g.local_posture_flags != flags ||
                         std::fabs(g.local_alt_offset - safe_alt) > 0.01f ||
                         std::fabs(g.local_pitch - safe_pitch) > 0.01f ||
                         std::fabs(g.local_speed - safe_speed) > 0.01f;
    if (!changed)
        return;

    g.local_posture_flags = flags;
    g.local_alt_offset = safe_alt;
    g.local_pitch = safe_pitch;
    g.local_speed = safe_speed;
    g.local_ext_pushed = (flags != 0u);
    rt.api->puppet_set_local_ext(rt.self, flags, safe_alt, safe_pitch, safe_speed);
    update_diag(rt);
}

void reset_local_posture(CompatHubRuntime& rt)
{
    if (g.local_ext_pushed || g.local_posture_flags != 0u) {
        g.local_posture_flags = 0u;
        g.local_alt_offset = 0.0f;
        g.local_pitch = 0.0f;
        g.local_speed = 0.0f;
        g.local_ext_pushed = false;
        if (rt.ready() && SC_SDK_HAS(rt.api, puppet_set_local_ext))
            rt.api->puppet_set_local_ext(rt.self, 0u, 0.0f, 0.0f, 0.0f);
        update_diag(rt);
    }
}

// Classify well-known Spore / SporeEat animation IDs into posture flags.
uint32_t classify_anim_posture(uint32_t anim_id, bool& is_normal_locomotion) noexcept
{
    is_normal_locomotion = false;
    switch (anim_id) {
    // Swim / Dive animations (Spore + EatDive)
    case 0x052882B6u: // gen_swim_idle
    case 0x052882B7u: // gen_swim_move
    case 0x04D23C1Au: // swim_dive
    case 0x0644E101u: // eat_dive
        return kSeFlagDive;
    // Flight / Glide animations (Spore + 3 EatFlight styles)
    case 0x0546F15Au: // gen_glide
    case 0x0546F15Bu: // gen_flap
    case 0x0546F15Cu: // gen_fly_hover
    case 0x0644E201u: // eat_flight_glide
    case 0x0644E202u: // eat_flight_flap
    case 0x0644E203u: // eat_flight_hover
        return kSeFlagFlight;
    // Sleep / Sit / Rest animations
    case 0x042B9170u: // crg_sleep
    case 0x042B9171u: // crg_sit
    case 0x0644E301u: // eat_sleep
        return kSeFlagSleep;
    // Emote / Social dance animations
    case 0x04E1A220u: // gen_emote_dance
    case 0x0644E401u: // eat_emote
        return kSeFlagEmote;
    // Grab / Carry animations
    case 0x039B1D50u: // crg_pickup
    case 0x0644E501u: // eat_grab
        return kSeFlagGrab;
    // Normal locomotion / idle animations -> clear posture cleanly
    case 0x01C41B30u: // gen_idle
    case 0x01C41B31u: // gen_walk
    case 0x01C41B32u: // gen_run
    case 0x05B2C610u: // crg_idle
        is_normal_locomotion = true;
        return 0u;
    default:
        return 0u;
    }
}

ScHookResult SC_CDECL on_creature_action(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_pose || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCreatureAction*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCreatureAction))
        return SC_HOOK_CONTINUE;

    // Detect SporeEat posture action messages (dive, flight, sleep, emote, grab, normal walk).
    // Default radial offset to 0.0f so skip_ground_clamp preserves exact 3D game::position().
    switch (ev->action_id) {
    case 0x0644E100u:
        push_local_posture(*g.rt, kSeFlagDive, 0.0f, 0.0f, 1.0f);
        break;
    case 0x0644E200u:
        push_local_posture(*g.rt, kSeFlagFlight, 0.0f, 0.0f, 1.5f);
        break;
    case 0x0644E300u:
        push_local_posture(*g.rt, kSeFlagSleep, 0.0f, 0.0f, 0.0f);
        break;
    case 0x0644E400u:
        push_local_posture(*g.rt, kSeFlagEmote, 0.0f, 0.0f, 0.0f);
        break;
    case 0x0644E500u:
        push_local_posture(*g.rt, kSeFlagGrab, 0.0f, 0.0f, 0.0f);
        break;
    case 0x0644E000u:
        reset_local_posture(*g.rt);
        break;
    default:
        break;
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_play_animation(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_pose || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvPlayAnimation*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvPlayAnimation))
        return SC_HOOK_CONTINUE;
    if (ev->is_local == 0u || ev->is_puppet != 0u)
        return SC_HOOK_CONTINUE;

    bool normal_loco = false;
    const uint32_t posture = classify_anim_posture(ev->anim_id, normal_loco);
    if (posture != 0u) {
        push_local_posture(*g.rt, posture, 0.0f, 0.0f, 1.0f);
    } else if (normal_loco) {
        reset_local_posture(*g.rt);
    }
    return SC_HOOK_CONTINUE;
}

ScHookResult SC_CDECL on_puppet_pose(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_pose || !raw_ev)
        return SC_HOOK_CONTINUE;
    auto* ev = static_cast<ScEvPuppetPose*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvPuppetPose))
        return SC_HOOK_CONTINUE;

    // Fallback law (+500): never clobber pose overrides already set by an earlier native SDK mod.
    if (ev->override_pos != 0u || ev->override_quat != 0u ||
        ev->override_anim != 0u || ev->skip_ground_clamp != 0u) {
        return SC_HOOK_CONTINUE;
    }

    if ((ev->custom_flags & (kSeFlagDive | kSeFlagFlight)) != 0u) {
        ev->skip_ground_clamp = 1u;
        // Apply any explicit non-zero radial offset along normalize(ev->pos) on Spore's spherical planet.
        if (std::isfinite(ev->ext_f[0]) &&
            std::isfinite(ev->pos[0]) && std::isfinite(ev->pos[1]) && std::isfinite(ev->pos[2])) {
            const float dr = std::clamp(ev->ext_f[0], kMinAltOffset, kMaxAltOffset);
            if (std::fabs(dr) > 1e-4f) {
                const float len2 = ev->pos[0] * ev->pos[0] +
                                   ev->pos[1] * ev->pos[1] +
                                   ev->pos[2] * ev->pos[2];
                if (std::isfinite(len2) && len2 > 1e-6f) {
                    const float len = std::sqrt(len2);
                    if (len > 1e-3f) {
                        const float scale = dr / len;
                        ev->pos[0] += ev->pos[0] * scale;
                        ev->pos[1] += ev->pos[1] * scale;
                        ev->pos[2] += ev->pos[2] * scale;
                        ev->override_pos = 1u;
                    }
                }
            }
        }
        g.pose_overrides++;
        return SC_HOOK_MODIFIED;
    }
    return SC_HOOK_CONTINUE;
}

// -------------------------------------------------------------------------
// World Objects Replication Subscriber
// -------------------------------------------------------------------------

void SC_CDECL on_world_obj_event(void* /*user*/, uint32_t event_kind,
                                 const ScWorldObjectState* state,
                                 const uint8_t* custom_data, uint32_t custom_len)
{
    if (!g.alive || !g.active_wobj)
        return;
    g.wobj_events++;
    if (event_kind == SC_WOBJ_SNAPSHOT_END || !state) {
        if (g.rt)
            update_diag(*g.rt);
        return;
    }
    if (event_kind == SC_WOBJ_REMOVE) {
        g.world_objs.erase(state->obj_id);
    } else if (event_kind == SC_WOBJ_SPAWN || event_kind == SC_WOBJ_UPDATE) {
        if (g.world_objs.size() < SC_WOBJ_MAX_PER_MOD || g.world_objs.count(state->obj_id) != 0u) {
            TrackedWorldObj& slot = g.world_objs[state->obj_id];
            slot.state = *state;
            if (custom_data && custom_len > 0u) {
                const uint32_t clamped = std::min<uint32_t>(custom_len, SC_WOBJ_MAX_CUSTOM_BYTES);
                slot.custom.assign(custom_data, custom_data + clamped);
            } else {
                slot.custom.clear();
            }
        }
    }
    if (g.rt)
        update_diag(*g.rt);
}

// -------------------------------------------------------------------------
// EatDepth D3D9 Coexistence
// -------------------------------------------------------------------------

ScHookResult SC_CDECL on_d3d_reset(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g.alive || !g.active_d3d || !g.rt || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvD3dReset*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvD3dReset))
        return SC_HOOK_CONTINUE;

    if (ev->phase == 0u)
        g.d3d_resets_before++;
    else if (ev->phase == 1u)
        g.d3d_resets_after++;

    if (SC_SDK_HAS(g.rt->api, d3d_inside_overlay) && g.rt->api->d3d_inside_overlay() != 0u)
        g.d3d_overlay_hits++;

    update_diag(*g.rt);
    return SC_HOOK_CONTINUE;
}

} // namespace

// -------------------------------------------------------------------------
// Public Shim Lifecycle (compathub_shims.h)
// -------------------------------------------------------------------------

void init(CompatHubRuntime& rt)
{
    g = ShimState{};
    g.rt = &rt;
    g.initialized = true;
    g.alive = true;
    g.generation = 1u;
    g.wfiles_generation = 1u;
    g.dds_session_gen = 0u;
    g.was_in_session = false;
    rt.diag_sporeeat.clear();
}

void apply_matches(CompatHubRuntime& rt, const MatchSummary& summary)
{
    g.rt = &rt;
    const bool was_active_dds    = g.active_dds;
    const bool was_active_wfiles = g.active_wfiles;
    const bool want_base   = rt.active() && has_shim(summary, SHIM_SPOREEAT);
    const bool want_dds    = want_base && rt.opts.sporeeat_spainter_dds;
    const bool want_pose   = want_base && rt.opts.sporeeat_puppet_pose;
    const bool want_wobj   = want_base && rt.opts.sporeeat_world_objs;
    const bool want_wfiles = want_base && rt.opts.sporeeat_world_files;
    const bool want_d3d    = want_base;

    // 1. Spainter DDS sync hooks & sidecar subscription.
    if (want_dds) {
        if (g.h_creation_ser == SC_HOOK_HANDLE_INVALID)
            g.h_creation_ser = rt.add_hook(SC_HOOK_CREATION_SERIALIZE, kCompatHubFallbackPriority, &on_creation_serialize);
        if (g.sub_sidecar == SC_SIDECAR_SUB_INVALID && SC_SDK_HAS(rt.api, creation_sidecar_subscribe)) {
            g.sub_sidecar = rt.api->creation_sidecar_subscribe(rt.self, &on_creation_sidecar, nullptr, nullptr);
        }
        if (!was_active_dds && rt.in_session) {
            g.was_in_session = true;
            if (g.dds_session_gen == 0u)
                g.dds_session_gen = 1u;
            g.last_dds_poll_sec = -10.0;
        }
    } else {
        rt.remove_hook(g.h_creation_ser);
        if (g.sub_sidecar != SC_SIDECAR_SUB_INVALID) {
            if (SC_SDK_HAS(rt.api, creation_sidecar_unsubscribe))
                rt.api->creation_sidecar_unsubscribe(rt.self, g.sub_sidecar);
            g.sub_sidecar = SC_SIDECAR_SUB_INVALID;
        }
        g.generation++;
        g.inflight_blobs.clear();
        reset_remote_dds_session_state(true);
    }
    g.active_dds = want_dds;

    // 2. Per-world files P2P transport (save hook + sync_kv("se_wfiles") subscription).
    if (want_wfiles) {
        if (g.h_save_before == SC_HOOK_HANDLE_INVALID)
            g.h_save_before = rt.add_hook(SC_HOOK_SAVE_BEFORE, kCompatHubFallbackPriority, &on_save_before);
        if (g.sub_wfiles_kv == SC_SUB_HANDLE_INVALID && SC_SDK_HAS(rt.api, sync_kv_subscribe)) {
            ScSubHandle sub = SC_SUB_HANDLE_INVALID;
            if (rt.api->sync_kv_subscribe(rt.self, kWfilesSyncKvKey, &on_wfiles_sync_kv, nullptr, nullptr, &sub) == SC_OK)
                g.sub_wfiles_kv = sub;
        }
    } else {
        rt.remove_hook(g.h_save_before);
        if (g.sub_wfiles_kv != SC_SUB_HANDLE_INVALID) {
            if (SC_SDK_HAS(rt.api, sync_kv_unsubscribe))
                rt.api->sync_kv_unsubscribe(g.sub_wfiles_kv);
            g.sub_wfiles_kv = SC_SUB_HANDLE_INVALID;
        }
        g.wfiles_generation++;
        reset_remote_wfiles_session_state();
    }
    g.active_wfiles = want_wfiles;

    if (!was_active_wfiles && want_wfiles && rt.in_session) {
        if (rt.is_host)
            mirror_world_files_upload(rt, true);
        else
            pull_wfiles_manifest_from_kv(rt);
    }

    // 3. Puppet pose sync hooks.
    if (want_pose) {
        if (g.h_creature_action == SC_HOOK_HANDLE_INVALID)
            g.h_creature_action = rt.add_hook(SC_HOOK_CREATURE_ACTION, kCompatHubFallbackPriority, &on_creature_action);
        if (g.h_play_anim == SC_HOOK_HANDLE_INVALID)
            g.h_play_anim = rt.add_hook(SC_HOOK_PLAY_ANIMATION, kCompatHubFallbackPriority, &on_play_animation);
        if (g.h_puppet_pose == SC_HOOK_HANDLE_INVALID)
            g.h_puppet_pose = rt.add_hook(SC_HOOK_PUPPET_POSE, kCompatHubFallbackPriority, &on_puppet_pose);
    } else {
        rt.remove_hook(g.h_creature_action);
        rt.remove_hook(g.h_play_anim);
        rt.remove_hook(g.h_puppet_pose);
        reset_local_posture(rt);
    }
    g.active_pose = want_pose;

    // 4. World objects subscription.
    if (want_wobj) {
        if (g.sub_wobj == SC_WOBJ_SUB_INVALID && SC_SDK_HAS(rt.api, world_obj_subscribe))
            g.sub_wobj = rt.api->world_obj_subscribe(rt.self, &on_world_obj_event, nullptr, nullptr);
    } else {
        if (g.sub_wobj != SC_WOBJ_SUB_INVALID) {
            if (SC_SDK_HAS(rt.api, world_obj_unsubscribe))
                rt.api->world_obj_unsubscribe(rt.self, g.sub_wobj);
            g.sub_wobj = SC_WOBJ_SUB_INVALID;
        }
        g.world_objs.clear();
    }
    g.active_wobj = want_wobj;

    // 5. EatDepth D3D9 reset hook.
    if (want_d3d) {
        if (g.h_d3d_reset == SC_HOOK_HANDLE_INVALID)
            g.h_d3d_reset = rt.add_hook(SC_HOOK_D3D_RESET, kCompatHubFallbackPriority, &on_d3d_reset);
    } else {
        rt.remove_hook(g.h_d3d_reset);
    }
    g.active_d3d = want_d3d;

    if (want_base) {
        update_diag(rt);
    } else {
        rt.diag_sporeeat.clear();
        rt.notify_diag_changed();
    }
}

void on_tick(CompatHubRuntime& rt, double now_seconds, float /*dt_seconds*/)
{
    if (!g.alive || !g.active_dds || !rt.active() || !rt.in_session)
        return;
    g.writes_in_burst = 0u;
    refresh_write_burst_window(rt);
    if (now_seconds - g.last_dds_poll_sec < kDdsPollIntervalSec)
        return;
    g.last_dds_poll_sec = now_seconds;
    poll_dibujos_dir(rt, true);
}

bool on_net_message(CompatHubRuntime& rt, uint32_t from_peer_id, uint16_t opcode,
                    const uint8_t* data, uint32_t len, uint32_t /*flags*/)
{
    if (!g.alive)
        return false;

    if (opcode == OP_SPOREEAT_DDS_ANNOUNCE) {
        if (!g.active_dds || !rt.active() || !rt.in_session || from_peer_id == rt.local_peer_id)
            return true;
        if (!data || len < kSpntNetSize)
            return true;
        if (std::memcmp(data, kSpntMagic, 4u) != 0)
            return true;
        const uint32_t sheet_inst = read_u32_le(data + 4u);
        const uint64_t blob_hash64 = read_u64_le(data + 8u);
        if (sheet_inst != 0u && blob_hash64 != 0ull)
            request_sheet_if_needed(rt, sheet_inst, blob_hash64, from_peer_id);
        return true;
    }

    if (opcode == OP_SPOREEAT_STATE) {
        // 1. Optional compact SporeEat world-object update ("SEWO") in CompatHub's namespace.
        if (data && len >= kSewoRemoveSize && std::memcmp(data, kSewoMagic, 4u) == 0) {
            if (!g.active_wobj || !rt.active() || !rt.in_session)
                return true;
            SewoPacket pkt{};
            if (!decode_sewo_packet(data, len, pkt))
                return true;
            if (rt.is_host) {
                if (pkt.subop == SE_STATE_WOBJ_UPSERT) {
                    auto it = g.world_objs.find(pkt.state.obj_id);
                    if (it != g.world_objs.end() && it->second.state.owner_peer != from_peer_id &&
                        from_peer_id != SC_PEER_HOST) {
                        return true;
                    }
                    if (it == g.world_objs.end() && g.world_objs.size() >= SC_WOBJ_MAX_PER_MOD)
                        return true;
                    pkt.state.owner_peer = from_peer_id;
                    if (SC_SDK_HAS(rt.api, world_obj_upsert)) {
                        rt.api->world_obj_upsert(
                            rt.self, &pkt.state,
                            pkt.custom.empty() ? nullptr : pkt.custom.data(),
                            static_cast<uint32_t>(pkt.custom.size()));
                    }
                } else if (pkt.subop == SE_STATE_WOBJ_REMOVE) {
                    auto it = g.world_objs.find(pkt.state.obj_id);
                    if (it != g.world_objs.end() &&
                        (it->second.state.owner_peer == from_peer_id || from_peer_id == SC_PEER_HOST) &&
                        SC_SDK_HAS(rt.api, world_obj_remove)) {
                        rt.api->world_obj_remove(rt.self, pkt.state.obj_id);
                    }
                }
            } else if (from_peer_id == SC_PEER_HOST) {
                if (pkt.subop == SE_STATE_WOBJ_REMOVE) {
                    g.world_objs.erase(pkt.state.obj_id);
                    g.wobj_events++;
                    update_diag(rt);
                } else if (pkt.subop == SE_STATE_WOBJ_UPSERT) {
                    if (g.world_objs.size() < SC_WOBJ_MAX_PER_MOD || g.world_objs.count(pkt.state.obj_id) != 0u) {
                        TrackedWorldObj& slot = g.world_objs[pkt.state.obj_id];
                        slot.state = pkt.state;
                        slot.custom = std::move(pkt.custom);
                        g.wobj_events++;
                        update_diag(rt);
                    }
                }
            }
            return true;
        }

        // 2. Host -> Guest world-file manifest refresh notification (empty payload or subop 0).
        if (g.active_wfiles && rt.active() && rt.in_session && from_peer_id == SC_PEER_HOST && !rt.is_host &&
            (len == 0u || (data && data[0] == SE_STATE_REFRESH_WFILES))) {
            pull_wfiles_manifest_from_kv(rt);
        }
        return true;
    }

    return false;
}

void on_session_change(CompatHubRuntime& rt, bool in_session, bool is_host,
                       uint32_t /*stage*/, uint32_t /*world_id*/)
{
    if (!g.alive)
        return;

    if (!in_session) {
        g.was_in_session = false;
        g.generation++;
        g.wfiles_generation++;
        g.world_objs.clear();
        g.inflight_blobs.clear();
        reset_remote_dds_session_state(false);
        reset_remote_wfiles_session_state();
        reset_local_posture(rt);
        if (g.active_dds || g.active_pose || g.active_wobj || g.active_wfiles || g.active_d3d)
            update_diag(rt);
        return;
    }

    const bool is_new_session = !g.was_in_session;
    if (is_new_session) {
        g.was_in_session = true;
        g.dds_session_gen = dds_advance_session_gen(g.dds_session_gen);
    }

    if (g.active_wfiles) {
        if (is_host)
            mirror_world_files_upload(rt, is_new_session);
        else
            pull_wfiles_manifest_from_kv(rt);
    }

    if (g.active_dds) {
        g.last_dds_poll_sec = -10.0;
        poll_dibujos_dir(rt, true, is_new_session);
    }
}

void shutdown(CompatHubRuntime& rt)
{
    g.alive = false;
    g.was_in_session = false;
    g.generation++;
    g.wfiles_generation++;

    rt.remove_hook(g.h_creation_ser);
    rt.remove_hook(g.h_creature_action);
    rt.remove_hook(g.h_play_anim);
    rt.remove_hook(g.h_puppet_pose);
    rt.remove_hook(g.h_d3d_reset);
    rt.remove_hook(g.h_save_before);

    if (g.sub_wfiles_kv != SC_SUB_HANDLE_INVALID) {
        if (SC_SDK_HAS(rt.api, sync_kv_unsubscribe))
            rt.api->sync_kv_unsubscribe(g.sub_wfiles_kv);
        g.sub_wfiles_kv = SC_SUB_HANDLE_INVALID;
    }
    if (g.sub_sidecar != SC_SIDECAR_SUB_INVALID) {
        if (SC_SDK_HAS(rt.api, creation_sidecar_unsubscribe))
            rt.api->creation_sidecar_unsubscribe(rt.self, g.sub_sidecar);
        g.sub_sidecar = SC_SIDECAR_SUB_INVALID;
    }
    if (g.sub_wobj != SC_WOBJ_SUB_INVALID) {
        if (SC_SDK_HAS(rt.api, world_obj_unsubscribe))
            rt.api->world_obj_unsubscribe(rt.self, g.sub_wobj);
        g.sub_wobj = SC_WOBJ_SUB_INVALID;
    }

    reset_local_posture(rt);
    reset_remote_dds_session_state(true);
    reset_remote_wfiles_session_state();
    g.known_sheets.clear();
    g.inflight_blobs.clear();
    g.world_objs.clear();
    g.dir_override_w.clear();
    g.dds_session_gen = 0u;
    g.active_dds = false;
    g.active_pose = false;
    g.active_wobj = false;
    g.active_wfiles = false;
    g.active_d3d = false;
    g.initialized = false;
    g.rt = nullptr;
    rt.diag_sporeeat.clear();
}

// -------------------------------------------------------------------------
// Internal Helpers Called by compathub_main.cpp (Cheat Console & Selftest)
// -------------------------------------------------------------------------

bool set_dir_override_utf8(CompatHubRuntime& rt, const char* path_utf8)
{
    if (!path_utf8 || !*path_utf8) {
        g.generation++;
        g.wfiles_generation++;
        g.dir_override_w.clear();
        g.known_sheets.clear();
        g.inflight_blobs.clear();
        reset_remote_dds_session_state(true);
        reset_remote_wfiles_session_state();
        g.last_dds_poll_sec = -10.0;
        if (g.active_dds || g.active_pose || g.active_wobj || g.active_wfiles || g.active_d3d)
            update_diag(rt);
        return true;
    }
    std::wstring w = utf8_to_wide(path_utf8);
    for (wchar_t& c : w) {
        if (c == L'/')
            c = L'\\';
    }
    while (!w.empty() && w.back() == L'\\')
        w.pop_back();
    if (!is_safe_base_dir_w(w))
        return false;
    g.generation++;
    g.wfiles_generation++;
    g.dir_override_w = std::move(w);
    g.known_sheets.clear();
    g.inflight_blobs.clear();
    reset_remote_dds_session_state(true);
    reset_remote_wfiles_session_state();
    g.last_dds_poll_sec = -10.0;
    if (SC_SDK_HAS(rt.api, log))
        rt.api->log(rt.self, SC_LOG_INFO, "compathub.sporeeat: dir override set to '%s'", path_utf8);
    update_diag(rt);
    return true;
}

void on_peer_leave(CompatHubRuntime& rt, uint32_t peer_id)
{
    if (!g.alive)
        return;
    if (g.peer_dds_quotas.erase(peer_id) > 0u) {
        if (g.active_dds || g.active_pose || g.active_wobj || g.active_wfiles || g.active_d3d)
            update_diag(rt);
    }
}

void announce_known_sheets_to_peer(CompatHubRuntime& rt, uint32_t peer_id)
{
    if (!g.alive || !g.active_dds || !rt.active() || !rt.in_session || !rt.is_host)
        return;
    if (peer_id == SC_PEER_INVALID || peer_id == rt.local_peer_id)
        return;
    size_t sent = 0u;
    for (const auto& [inst, ks] : g.known_sheets) {
        if (++sent > kMaxDdsScanFiles)
            break;
        if (!dds_sheet_eligible_for_peer_announce(ks, g.dds_session_gen))
            continue;
        uint8_t pkt[kSpntNetSize] = {};
        std::memcpy(pkt, kSpntMagic, 4u);
        write_u32_le(pkt + 4u, inst);
        write_u64_le(pkt + 8u, ks.blob_hash64);
        rt.send_to_peer(peer_id, OP_SPOREEAT_DDS_ANNOUNCE, pkt, kSpntNetSize, SC_NET_SEND_RELIABLE);
    }
}

bool sync_now(CompatHubRuntime& rt, uint32_t probe_instance, std::string& out_report)
{
    if (!g.alive || !g.rt || !rt.active()) {
        out_report = "inactive";
        return false;
    }
    bool ok = false;
    if (probe_instance != 0u) {
        ScResourceKey ck{probe_instance, kSpainterCreationType, kSpainterCreationGroup};
        uint64_t hash64 = 0ull;
        if (publish_sheet_file(rt, probe_instance, ck, true, &hash64)) {
            char buf[96] = {};
            std::snprintf(buf, sizeof(buf), "pub:%08X:%016llX",
                          static_cast<unsigned>(probe_instance),
                          static_cast<unsigned long long>(hash64));
            g.last_probe = buf;
            out_report = buf;
            ok = true;
        } else if (SC_SDK_HAS(rt.api, creation_sidecar_get)) {
            ScCreationSidecarInfo sc_info{};
            sc_info.struct_size = static_cast<uint32_t>(sizeof(sc_info));
            uint8_t mbuf[64] = {};
            uint32_t mlen = 0u;
            if (rt.api->creation_sidecar_get(rt.self, &ck, &sc_info, mbuf,
                                             static_cast<uint32_t>(sizeof(mbuf)), &mlen) == SC_OK &&
                sc_info.blob_hash64 != 0ull) {
                request_sheet_if_needed(rt, probe_instance, sc_info.blob_hash64, sc_info.owner_peer);
                char buf[96] = {};
                std::snprintf(buf, sizeof(buf), "req:%08X:%016llX",
                              static_cast<unsigned>(probe_instance),
                              static_cast<unsigned long long>(sc_info.blob_hash64));
                g.last_probe = buf;
                out_report = buf;
                ok = true;
            } else {
                g.last_probe = "miss";
                out_report = "miss";
            }
        }
    } else {
        poll_dibujos_dir(rt, true, true);
        if (g.active_wfiles) {
            if (rt.authoritative())
                mirror_world_files_upload(rt, true);
            else
                pull_wfiles_manifest_from_kv(rt);
        }
        g.last_probe = "sync_ok";
        out_report = "sync_ok";
        ok = true;
    }
    update_diag(rt);
    return ok;
}

bool run_selftest(CompatHubRuntime& /*rt*/, std::string& out_report)
{
    uint32_t inst = 0u;
    if (!parse_strict_sheet_filename_w(L"sheet_0A1B2C3D.dds", inst) || inst != 0x0A1B2C3Du) {
        out_report = "sheet_valid_failed";
        return false;
    }
    if (parse_strict_sheet_filename_w(L"../sheet_0A1B2C3D.dds", inst) ||
        parse_strict_sheet_filename_w(L"sheet_0A1B2C3.dds", inst) ||
        parse_strict_sheet_filename_w(L"sheet_0A1B2C3D.txt", inst) ||
        parse_strict_sheet_filename_w(L"sheet_00000000.dds", inst) ||
        parse_strict_sheet_filename_w(L"C:\\sheet_0A1B2C3D.dds", inst)) {
        out_report = "sheet_reject_failed";
        return false;
    }

    // Valid 128-byte DDS_HEADER + 4096-byte pixel payload (4224 B total).
    std::vector<uint8_t> good_dds(128u + 4096u, 0x5Au);
    std::fill(good_dds.begin(), good_dds.begin() + 128u, 0u);
    good_dds[0] = 'D';
    good_dds[1] = 'D';
    good_dds[2] = 'S';
    good_dds[3] = ' ';
    write_u32_le(good_dds.data() + 4u,  kDdsHeaderSize);      // dwSize = 124
    write_u32_le(good_dds.data() + 8u,  0x00001007u);         // dwFlags
    write_u32_le(good_dds.data() + 12u, 64u);                 // dwHeight = 64
    write_u32_le(good_dds.data() + 16u, 64u);                 // dwWidth = 64
    write_u32_le(good_dds.data() + 76u, kDdsPixelFormatSize); // ddspf.dwSize = 32
    write_u32_le(good_dds.data() + 80u, 0x00000041u);         // ddspf.dwFlags
    write_u32_le(good_dds.data() + 108u, 0x00001000u);        // dwCaps

    std::vector<uint8_t> bad_magic = good_dds;
    bad_magic[0] = 'P';
    std::vector<uint8_t> bad_hdr_sz = good_dds;
    write_u32_le(bad_hdr_sz.data() + 4u, 120u);
    std::vector<uint8_t> bad_dim_zero = good_dds;
    write_u32_le(bad_dim_zero.data() + 16u, 0u);
    std::vector<uint8_t> bad_dim_huge = good_dds;
    write_u32_le(bad_dim_huge.data() + 12u, kMaxDdsDimension + 1u);
    std::vector<uint8_t> bad_pf_sz = good_dds;
    write_u32_le(bad_pf_sz.data() + 76u, 16u);

    if (!is_valid_dds_payload(good_dds.data(), good_dds.size()) ||
        is_valid_dds_payload(good_dds.data(), 128u) ||
        is_valid_dds_payload(good_dds.data(), 8u) ||
        is_valid_dds_payload(bad_magic.data(), bad_magic.size()) ||
        is_valid_dds_payload(bad_hdr_sz.data(), bad_hdr_sz.size()) ||
        is_valid_dds_payload(bad_dim_zero.data(), bad_dim_zero.size()) ||
        is_valid_dds_payload(bad_dim_huge.data(), bad_dim_huge.size()) ||
        is_valid_dds_payload(bad_pf_sz.data(), bad_pf_sz.size())) {
        out_report = "dds_header_failed";
        return false;
    }

    std::string k;
    if (!make_world_file_key(true, "game_01.txt", k) || k != "se_save_game_01.txt") {
        out_report = "wfile_valid_failed";
        return false;
    }
    if (is_allowlisted_world_filename("../game_01.txt") ||
        is_allowlisted_world_filename("game_01.exe") ||
        is_allowlisted_world_filename("CON.txt") ||
        is_allowlisted_world_filename("random.txt")) {
        out_report = "wfile_reject_failed";
        return false;
    }

    // P1-19 manifest transport codec check.
    const std::vector<WfileManifestEntry> sample_wf = {
        {"se_save_game_01.txt", 0x0123456789ABCDEFull, 512u},
        {"se_root_foods_01.txt", 0ull, 0u},
    };
    const std::string enc_wf = encode_wfiles_manifest(sample_wf);
    std::vector<WfileManifestEntry> dec_wf;
    size_t wf_rej = 0u;
    parse_wfiles_manifest(enc_wf + ";bad_key:1111222233334444:10", dec_wf, &wf_rej);
    if (dec_wf != sample_wf || wf_rej != 1u) {
        out_report = "wfile_manifest_failed";
        return false;
    }

    // P1-21 session-gen local provenance check.
    DdsSheetRecord rec{};
    rec.blob_hash64 = 0xCAFEBABE12345678ull;
    rec.last_write64 = 100ull;
    rec.size_bytes = 256u;
    rec.published = true;
    rec.local_authored = true;
    rec.published_session_gen = 1u;
    dds_reset_session_provenance(rec, false);
    if (!rec.local_authored ||
        dds_sheet_needs_publish(rec, 100ull, 256u, true, 1u) ||
        !dds_sheet_needs_publish(rec, 100ull, 256u, true, 2u)) {
        out_report = "dds_provenance_failed";
        return false;
    }

    // P1-20 SEWO packet codec check.
    ScWorldObjectState st{};
    st.struct_size = static_cast<uint32_t>(sizeof(st));
    st.obj_id = 42ull;
    st.scale = 1.0f;
    st.quat[3] = 1.0f;
    std::vector<uint8_t> sewo_bytes;
    SewoPacket sewo_out{};
    if (!encode_sewo_upsert(st, nullptr, 0u, sewo_bytes) ||
        !decode_sewo_packet(sewo_bytes.data(), sewo_bytes.size(), sewo_out) ||
        sewo_out.state.obj_id != 42ull) {
        out_report = "sewo_codec_failed";
        return false;
    }

    out_report = "ok";
    return true;
}

} // namespace compathub::shim_sporeeat
