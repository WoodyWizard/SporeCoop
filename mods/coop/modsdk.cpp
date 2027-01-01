// SporeCoop Modding SDK Host Runtime implementation.
// Implements ScModApi v1, managed shadow-copy loader, streaming DBPF scanner,
// external loader/hazard detection, 32-bit VA/LAA monitor, Family 11 networking,
// pstore/savestrip/autosave/UI bridges, and the `coop.mods` console command.

#include <winsock2.h>
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "version.h"
#ifndef COOP_VERSION
#define COOP_VERSION SC_VER_STR
#endif

#include "game.h"
#include "i18n.h"
#include "lifecycle.h"
#include "modes.h"
#include "modsdk.h"
#include "modsdk_hooks.h"
#include "modsdk_types.h"
#include "net/dbpf.h"
#include "net/protocol.h"
#include "net/utf8.h"
#include "net/wire/mods.h"
#include "player_life.h"
#include "savestrip.h"
#include "sporecoop_mod_sdk.h"
#include "sporekit_game.hpp"
#include "store.h"

namespace modsdk {

namespace {

// ---------------------------------------------------------------- Constants

constexpr uint32_t kMaxOverlayTextPerMod = 128u;
constexpr uint32_t kMaxOverlayTrisPerMod = 512u;
constexpr uint32_t kMaxHudLinesPerMod = 4u;
constexpr size_t kMaxJsonReadBytes = 512u * 1024u;
constexpr size_t kMaxDbpfIndexBytes = 32u * 1024u * 1024u;
constexpr uint32_t kMaxDbpfEntries = 250000u;
constexpr uint32_t kMaxDbpfDecodeRaw = 4u * 1024u * 1024u;
constexpr uint32_t kMaxDbpfDecodeOut = 8u * 1024u * 1024u;
constexpr double kMemPollIntervalSec = 5.0;
constexpr ScModHandle kRemoteSyncOwner = 0xFFFFFFFEu;
constexpr const char* kDiagRpcModId = "sporecoop.diag";
constexpr uint16_t kDiagRpcChannelId = 1u;
constexpr size_t kDiagRpcMaxPayload = 256u;
constexpr size_t kMaxSyncKvPerMod = 256u;
constexpr size_t kMaxExtEntitiesPerMod = 1024u;
constexpr size_t kMaxExtKeysPerEntity = 32u;
constexpr int kManagedPkgBasePrio = 1100;
constexpr uint16_t kPropTypeUInt32 = 0x000Au;
constexpr uint16_t kPropTypeFloat = 0x000Du;
// Verified EP1 0x41E9C0/0x41EA30/0x4280A0/0x542B80/0x93DAF0:
// 0x10=array, 0x20=alloc, 0x04=cleanup(heap free), 0x08=deep-copy; inline scalars only use 0x00 or 0x02.
constexpr uint16_t kPropFlagArrayOrHeapMask = 0x003Cu;

// ---------------------------------------------------------------- UTF-8 / Win32 Path Helpers

std::wstring widen_utf8(std::string_view s)
{
    if (s.empty())
        return {};
    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    if (need <= 0)
        return {};
    std::wstring out((size_t)need, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), need);
    return out;
}

std::string narrow_utf8(std::wstring_view w)
{
    if (w.empty())
        return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    if (need <= 0)
        return {};
    std::string out((size_t)need, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), out.data(), need, nullptr, nullptr);
    return out;
}

std::string to_lower_ascii(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back((char)std::tolower(c));
    return out;
}

std::string sanitize_id_part(std::string_view raw, size_t max_len = 30)
{
    std::string out;
    out.reserve(std::min(raw.size(), max_len));
    for (unsigned char c : raw) {
        char lc = (char)std::tolower(c);
        if ((lc >= 'a' && lc <= 'z') || (lc >= '0' && lc <= '9') || lc == '.' || lc == '_' || lc == '-') {
            if (lc == '.' && !out.empty() && out.back() == '.')
                continue;
            out.push_back(lc);
        } else if (!out.empty() && out.back() != '_') {
            out.push_back('_');
        }
        if (out.size() >= max_len)
            break;
    }
    while (!out.empty() && (out.front() == '.' || out.front() == '_' || out.front() == '-'))
        out.erase(out.begin());
    while (!out.empty() && (out.back() == '.' || out.back() == '_' || out.back() == '-'))
        out.pop_back();
    if (out.size() < 2)
        out += "00";
    return out;
}

std::wstring to_lower_w(std::wstring_view s)
{
    std::wstring out;
    out.reserve(s.size());
    for (wchar_t c : s)
        out.push_back((c >= L'A' && c <= L'Z') ? (wchar_t)(c - L'A' + L'a') : c);
    return out;
}

bool ends_with_ascii_ci(std::string_view s, std::string_view suffix)
{
    if (s.size() < suffix.size())
        return false;
    std::string_view tail = s.substr(s.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); i++) {
        if (std::tolower((unsigned char)tail[i]) != std::tolower((unsigned char)suffix[i]))
            return false;
    }
    return true;
}

bool is_safe_rel_path(std::string_view p, std::string_view required_ext = {})
{
    if (p.empty() || p.front() == '/' || p.front() == '\\' || p.back() == '/' || p.back() == '\\' ||
        p.find(':') != std::string_view::npos)
        return false;
    size_t i = 0;
    while (i < p.size()) {
        size_t j = p.find_first_of("/\\", i);
        if (j == std::string_view::npos)
            j = p.size();
        std::string_view seg = p.substr(i, j - i);
        if (seg.empty() || seg == "." || seg == "..")
            return false;
        i = j + 1;
    }
    if (!required_ext.empty() && !ends_with_ascii_ci(p, required_ext))
        return false;
    return true;
}

std::string hash64_short(uint64_t h)
{
    if (h == 0)
        return "";
    char b[20];
    snprintf(b, sizeof b, "%08x", (uint32_t)(h & 0xFFFFFFFFull));
    return b;
}

std::string hash64_full(uint64_t h)
{
    char b[24];
    snprintf(b, sizeof b, "%016llx", (unsigned long long)h);
    return b;
}

void copy_str_trunc(char* dst, size_t cap, std::string_view src)
{
    if (!dst || cap == 0)
        return;
    size_t n = std::min(src.size(), cap - 1u);
    if (n > 0)
        memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

uint16_t channel_id_from_name(std::string_view name)
{
    uint32_t h = mod_id_hash_sv(name);
    uint16_t id = (uint16_t)((h ^ (h >> 16)) & 0xFFFFu);
    return id == 0 ? 1u : id;
}

ScStageId stage_from_mode(uint32_t mode)
{
    switch (mode) {
    case modes::kMenu:     return SC_STAGE_MENU;
    case modes::kCell:     return SC_STAGE_CELL;
    case modes::kCreature: return SC_STAGE_CREATURE;
    case modes::kTribe:    return SC_STAGE_TRIBE;
    case modes::kCiv:      return SC_STAGE_CIV;
    case modes::kSpace:    return SC_STAGE_SPACE;
    case modes::kScenario: return SC_STAGE_ADVENTURE;
    case modes::kEdit:
    case modes::kEditor:   return SC_STAGE_EDITOR;
    case modes::kLoad:     return SC_STAGE_LOAD;
    default:               return SC_STAGE_NONE;
    }
}

bool read_file_bytes_capped(const std::wstring& path, size_t max_bytes, std::string& out)
{
    out.clear();
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart < 0 || (uint64_t)sz.QuadPart > max_bytes) {
        CloseHandle(f);
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    size_t got = 0;
    while (got < out.size()) {
        DWORD rd = 0;
        DWORD want = (DWORD)std::min<size_t>(out.size() - got, 65536u);
        if (!ReadFile(f, out.data() + got, want, &rd, nullptr) || rd == 0)
            break;
        got += rd;
    }
    CloseHandle(f);
    out.resize(got);
    return true;
}

uint64_t hash_file_stream_fnv64(const std::wstring& path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return 0;
    uint64_t h = 0xCBF29CE484222325ull;
    uint8_t buf[65536];
    DWORD rd = 0;
    bool any = false;
    while (ReadFile(f, buf, sizeof buf, &rd, nullptr) && rd > 0) {
        any = true;
        h = fnv1a_64(buf, rd, h);
    }
    CloseHandle(f);
    return any ? h : 0;
}

bool read_at_offset(HANDLE f, uint64_t offset, void* dst, uint32_t len)
{
    LARGE_INTEGER pos{};
    pos.QuadPart = (LONGLONG)offset;
    if (!SetFilePointerEx(f, pos, nullptr, FILE_BEGIN))
        return false;
    uint32_t got = 0;
    auto* p = static_cast<uint8_t*>(dst);
    while (got < len) {
        DWORD rd = 0;
        DWORD chunk = std::min<uint32_t>(len - got, 65536u);
        if (!ReadFile(f, p + got, chunk, &rd, nullptr) || rd == 0)
            return false;
        got += rd;
    }
    return true;
}

bool stream_hash_dbpf_file(const std::wstring& path, PackageHashSummary& out, uint64_t* out_size = nullptr,
                           uint32_t* out_rec_count = nullptr)
{
    out = {};
    if (out_size)
        *out_size = 0;
    if (out_rec_count)
        *out_rec_count = 0;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER fsz{};
    if (!GetFileSizeEx(f, &fsz) || fsz.QuadPart < 96) {
        CloseHandle(f);
        return false;
    }
    const uint64_t file_size = (uint64_t)fsz.QuadPart;
    if (out_size)
        *out_size = file_size;

    uint8_t hdr[96];
    if (!read_at_offset(f, 0, hdr, sizeof hdr)) {
        CloseHandle(f);
        return false;
    }
    dbpf::IndexInfo info{};
    if (!dbpf::index_info(hdr, sizeof hdr, info) || info.count > kMaxDbpfEntries || info.size > kMaxDbpfIndexBytes ||
        info.offset > file_size || (uint64_t)info.size > file_size - info.offset) {
        CloseHandle(f);
        return false;
    }
    std::vector<uint8_t> idx_buf(info.size);
    if (info.size > 0 && !read_at_offset(f, info.offset, idx_buf.data(), info.size)) {
        CloseHandle(f);
        return false;
    }
    std::vector<dbpf::Entry> entries;
    if (!dbpf::parse_index(idx_buf.data(), idx_buf.size(), info, entries)) {
        CloseHandle(f);
        return false;
    }
    if (out_rec_count)
        *out_rec_count = (uint32_t)entries.size();

    std::sort(entries.begin(), entries.end(), [](const dbpf::Entry& a, const dbpf::Entry& b) {
        if (a.key.type != b.key.type)
            return a.key.type < b.key.type;
        if (a.key.group != b.key.group)
            return a.key.group < b.key.group;
        if (a.key.instance != b.key.instance)
            return a.key.instance < b.key.instance;
        return a.offset < b.offset;
    });

    TgiHashAccumulator acc;
    std::vector<uint8_t> raw;
    std::vector<uint8_t> decoded;
    for (const auto& e : entries) {
        if (e.offset <= file_size && e.size <= file_size - e.offset && e.size <= kMaxDbpfDecodeRaw &&
            e.usize <= kMaxDbpfDecodeOut) {
            raw.resize(e.size);
            if (e.size == 0 || read_at_offset(f, e.offset, raw.data(), e.size)) {
                decoded.clear();
                if (dbpf::decode(e, raw.data(), decoded)) {
                    acc.add_record(e.key.type, e.key.group, e.key.instance, decoded.data(), decoded.size());
                } else {
                    acc.add_record(e.key.type, e.key.group, e.key.instance, raw.data(), raw.size());
                }
            } else {
                acc.add_record(e.key.type, e.key.group, e.key.instance, nullptr, 0);
            }
        } else {
            uint32_t sample = 0;
            if (e.offset < file_size) {
                sample = (uint32_t)std::min<uint64_t>(65536u, file_size - e.offset);
                raw.resize(sample);
                if (sample == 0 || !read_at_offset(f, e.offset, raw.data(), sample))
                    sample = 0;
            }
            acc.add_record(e.key.type, e.key.group, e.key.instance, sample ? raw.data() : nullptr, sample);
        }
    }
    CloseHandle(f);

    out = acc.finish();
    return true;
}

std::wstring module_dir_of(HMODULE mod)
{
    wchar_t buf[MAX_PATH * 2] = {};
    DWORD n = GetModuleFileNameW(mod, buf, (DWORD)std::size(buf));
    if (n == 0 || n >= std::size(buf))
        return {};
    std::wstring p(buf, n);
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring{} : p.substr(0, k);
}

std::wstring parent_dir(const std::wstring& p)
{
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring{} : p.substr(0, k);
}

bool get_module_image_bounds(HMODULE mod, uintptr_t& out_base, uint32_t& out_size)
{
    out_base = 0;
    out_size = 0;
    if (!mod)
        return false;
    auto* base = reinterpret_cast<const uint8_t*>(mod);
    if (!skg::readable(base, sizeof(IMAGE_DOS_HEADER)))
        return false;
    IMAGE_DOS_HEADER dos{};
    memcpy(&dos, base, sizeof(dos));
    if (dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0 || dos.e_lfanew > 0x10000)
        return false;
    const uint8_t* nt_ptr = base + (size_t)dos.e_lfanew;
    if (!skg::readable(nt_ptr, sizeof(IMAGE_NT_HEADERS32)))
        return false;
    IMAGE_NT_HEADERS32 nt{};
    memcpy(&nt, nt_ptr, sizeof(nt));
    if (nt.Signature != IMAGE_NT_SIGNATURE)
        return false;
    out_base = (uintptr_t)mod;
    out_size = nt.OptionalHeader.SizeOfImage;
    return out_size > 0;
}

// ---------------------------------------------------------------- Runtime State Structures

// Ownership-safe callback holder: snapshot invocations hold a std::shared_ptr<CallbackBox<Fn>>
// outside g_mu so re-entrant unregister/unload can mark `removed = true` without UAF, and
// ~CallbackBox() runs destroy(user) exactly once outside g_mu after the last caller finishes.
template <typename Fn>
struct CallbackBox {
    Fn fn = nullptr;
    void* user = nullptr;
    ScDestroyFn destroy = nullptr;
    std::atomic<bool> removed{false};

    CallbackBox(Fn f, void* u, ScDestroyFn d) : fn(f), user(u), destroy(d) {}
    ~CallbackBox()
    {
        if (destroy) {
            ScDestroyFn d = destroy;
            void* u = user;
            destroy = nullptr;
            user = nullptr;
            d(u);
        }
    }
    CallbackBox(const CallbackBox&) = delete;
    CallbackBox& operator=(const CallbackBox&) = delete;
};

struct OptionRuntime {
    ModOptionDecl decl;
    std::string tooltip;
    int32_t value = 0;
    std::shared_ptr<CallbackBox<ScOptionChangedFn>> cb;
};

struct ChannelRuntime {
    ScChannelId id = SC_CHANNEL_ID_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    std::string name;
    uint32_t flags = 0;
    std::shared_ptr<CallbackBox<ScNetRecvFn>> cb;
};

struct SyncKvSub {
    ScSubHandle handle = SC_SUB_HANDLE_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    std::string prefix;
    std::shared_ptr<CallbackBox<ScSyncKvFn>> cb;
};

struct ExtStateSub {
    ScSubHandle handle = SC_SUB_HANDLE_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    std::string prefix;
    std::shared_ptr<CallbackBox<ScExtStateFn>> cb;
};

struct HotkeyRuntime {
    ScHotkeyHandle handle = SC_HOTKEY_HANDLE_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    std::string action_id;
    uint32_t vk_code = 0;
    uint32_t mod_mask = 0;
    std::shared_ptr<CallbackBox<ScHotkeyFn>> cb;
    bool was_down = false;
};

struct ModTaskBox {
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    ScTaskFn fn = nullptr;
    ScDestroyFn destroy = nullptr;
    void* user = nullptr;
    bool claimed = false;
    bool in_flight = false;
    bool cancelled = false;
};

struct ModRecord {
    ScModHandle handle = SC_MOD_HANDLE_INVALID;
    ModManifest manifest;
    uint32_t id_hash = 0;
    std::wstring dir_w;
    std::wstring src_dll_w;
    std::wstring shadow_dll_w;
    std::vector<std::wstring> pkg_files_w;
    std::string path_hint;
    HMODULE module = nullptr;
    uintptr_t img_base = 0;
    uint32_t img_size = 0;
    void (SC_CDECL *on_unload)(void) = nullptr;
    bool from_disk = false;
    bool is_bridge = false;
    bool is_package_entry = false;
    bool is_managed_pkg = false;
    bool is_external_info = false;
    bool is_hazard = false;
    bool load_failed = false;
    std::string load_error;
    bool enabled = true;
    bool loaded = false;
    bool toggleable = true;
    bool restart_needed = false;
    bool has_conflict = false;
    std::string conflict_reason;
    uint32_t flags = 0;
    uint64_t content_hash64 = 0;
    uint64_t asset_hash64 = 0;
    int load_order_index = -1;
    bool inhibit_autosave = false;
    std::string inhibit_reason;
    uint32_t overlay_text_used = 0;
    uint32_t overlay_tris_used = 0;
    std::map<std::string, std::pair<std::string, uint32_t>> hud_lines;
    std::vector<OptionRuntime> options;
    std::map<std::string, std::map<std::string, std::string>> i18n_strings;
    std::shared_ptr<CallbackBox<ScDiagContextFn>> diag_cb;
};

struct PackageRecord {
    ScPackageInfo info{};
    std::wstring full_path;
};

struct PropKeyLess {
    bool operator()(const std::pair<ScResourceKey, uint32_t>& a, const std::pair<ScResourceKey, uint32_t>& b) const
    {
        if (a.first.group != b.first.group)
            return a.first.group < b.first.group;
        if (a.first.instance != b.first.instance)
            return a.first.instance < b.first.instance;
        if (a.first.type != b.first.type)
            return a.first.type < b.first.type;
        return a.second < b.second;
    }
};

// Spore App::Property inline value layout (size 0x14, verified EP1 0x428010 / 0x4280A0 / 0x542B80).
struct SporeInlineProperty {
    uint32_t data[4] = {0, 0, 0, 0};
    uint16_t flags = 0; // 0 = inline scalar (no heap allocation)
    uint16_t type = 0;  // 0x0A = uint32, 0x0D = float
};
static_assert(sizeof(SporeInlineProperty) == 0x14, "App::Property layout mismatch");

struct SavedPropOverride {
    bool existed_locally = false;
    uint16_t orig_type = 0;
    uint16_t orig_flags = 0;
    uint32_t orig_bits = 0;
    std::vector<ScModHandle> owners;
};

struct OwnedPropAudit {
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    PropAuditEntry entry;
};

struct SyncKvEntry {
    std::vector<uint8_t> data;
    uint32_t seq = 0;
};

// ---------------------------------------------------------------- Globals

const SkHost* g_H = nullptr;
SkMod* g_M = nullptr;
Ctx g_ctx{};
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_in_overlay{false};
std::atomic<uint32_t> g_hotkey_count{0u};
std::atomic<bool> g_pending_pkg_mount{false};
std::atomic<bool> g_pkg_mount_queued{false};

// Verified Spore engine symbols for managed .package DBPF mounting & App::IPropManager bridge
uintptr_t a_RmPtr = 0;
uintptr_t a_OpNew = 0;
uintptr_t a_DbCtor = 0;
uintptr_t a_PropMgrGet = 0;
uintptr_t a_GetPropList = 0;
uintptr_t a_PropGetUInt32 = 0;
uintptr_t a_PropGetFloat = 0;

std::mutex g_mu;
std::vector<std::unique_ptr<ModRecord>> g_mods;
std::vector<PackageRecord> g_packages;
std::map<std::wstring, void*> g_mounted_mod_dbs; // canonical lowercase path -> Resource::DatabasePackedFile*
int g_next_pkg_prio_off = 0;
std::set<std::string> g_disabled_ids;
MismatchPolicy g_policy = MismatchPolicy::Warn;
uint32_t g_next_mod_handle = 1u;
uint32_t g_next_sub_handle = 1u;
uint32_t g_next_hotkey_handle = 1u;
int g_shadow_gen = 0;
int g_load_seq = 0;
uint32_t g_hook_collisions = 0;
bool g_cur_save_was_autosave = false;

std::vector<ChannelRuntime> g_channels;
std::vector<SyncKvSub> g_kv_subs;
std::vector<ExtStateSub> g_ext_subs;
std::vector<HotkeyRuntime> g_hotkeys;

std::mutex g_tasks_mu;
std::vector<ModTaskBox*> g_pending_tasks;

// Per-session state (reset via SESSION_STATE / PLAYER_STATE)
std::map<uint8_t, std::vector<wire::mods::ModManifestEntry>> g_peer_manifests;
std::map<uint8_t, ModMatchReport> g_peer_reports;
MismatchPolicy g_host_policy = MismatchPolicy::Warn;
ModNetLimiter g_net_limiter;
ModManifestLimiter g_manifest_limiter;
std::map<uint32_t, std::map<std::string, SyncKvEntry>> g_sync_kv;
std::map<uint32_t, std::map<uint32_t, std::map<std::string, std::vector<uint8_t>>>> g_entity_ext;
uint64_t g_session_tick = 0;
bool g_session_started = false;
uint32_t g_last_world_id = 0;
uint32_t g_last_store_serial = 0;

// Mod KV store cache: mod_id -> (key -> bytes) for world, and mod_id -> player_key -> (key -> bytes)
std::map<std::string, std::map<std::string, std::vector<uint8_t>>> g_world_store_cache;
std::map<std::string, std::map<std::string, std::map<std::string, std::vector<uint8_t>>>> g_player_store_cache;

// Saved original App::PropertyList entries (restored on mod unload) & owner-bound UPE audit list
std::map<std::pair<ScResourceKey, uint32_t>, SavedPropOverride, PropKeyLess> g_prop_saved;
std::vector<OwnedPropAudit> g_upe_audits;

// Throttled 32-bit VA & 4GB/LAA status
ScMemoryStatus g_mem_status{};
double g_mem_last_poll = -100.0;

// Built-in diagnostic RPC stats (for `coop.mods test_rpc <msg>`)
uint32_t g_diag_rpc_sent = 0;
uint32_t g_diag_rpc_recv = 0;
std::string g_diag_rpc_last;

// Forward declarations
void persist_disabled_ids_locked();
void persist_policy_locked();
std::vector<wire::mods::ModManifestEntry> build_local_manifest_entries_locked();
void send_manifest_to_peer(uint8_t peer_id, uint8_t msg_flags, uint8_t diff_status, const std::string& status_text);
void push_host_sync_state_to_peer(uint8_t peer_id);
void broadcast_option_sync(uint32_t mod_hash, const std::string& key, int32_t val);
void broadcast_limit_sync(ScLimitKind kind, uint32_t cap);
int32_t clamp_option_value(const ModOptionDecl& d, int32_t val);
ModRecord* find_mod_by_id_locked(std::string_view id);

void mount_pending_managed_packages();
void restore_props_for_mod(ScModHandle owner);
void teardown_loaded_mod(ScModHandle handle, void(SC_CDECL *on_unload)(void), HMODULE module,
                         const std::wstring& shadow_path, const std::string& id, bool clear_record_fields);

// ---------------------------------------------------------------- Managed DBPF Mounting (Spore IResourceManager)

// Serialize cResourceManager::RegisterDatabase (EP1 0x008E1000) against background resource loader threads
// using RM+0x2C EA::Thread::Mutex::Lock/Unlock (0x00922440 / 0x00922500), mirroring creations.cpp/space_adv_dbpf.cpp.
class ModRmListLock {
    void* mutex_ = nullptr;
    uintptr_t unlock_ = 0;

public:
    explicit ModRmListLock(void* rm)
    {
        if (!g_H || !rm || !skg::readable(rm, 0x30))
            return;
        uint8_t* list = *(uint8_t**)((uint8_t*)rm + 0x2C);
        if (!list || !skg::readable(list, 0x30))
            return;
        uintptr_t lock_fn = g_H->rebase(0x00922440u);
        uintptr_t unlock_fn = g_H->rebase(0x00922500u);
        if (!lock_fn || !unlock_fn || !skg::readable((const void*)lock_fn, 8) ||
            !skg::readable((const void*)unlock_fn, 7))
            return;
        const auto* lb = (const uint8_t*)lock_fn;
        const auto* ub = (const uint8_t*)unlock_fn;
        if (lb[0] != 0x53 || lb[1] != 0x56 || lb[2] != 0x8B || lb[3] != 0xF1 ||
            ub[0] != 0xFF || ub[1] != 0x49 || ub[2] != 0x20)
            return;
        void* m = list + 0x10;
        const uint32_t kInfinite = 0xFFFFFFFFu;
        skg::thiscall<int>(lock_fn, m, &kInfinite);
        mutex_ = m;
        unlock_ = unlock_fn;
    }
    ~ModRmListLock()
    {
        if (mutex_ && unlock_)
            skg::thiscall<int>(unlock_, mutex_);
    }
    ModRmListLock(const ModRmListLock&) = delete;
    ModRmListLock& operator=(const ModRmListLock&) = delete;
};

void* get_resource_manager()
{
    if (!a_RmPtr || !skg::readable((const void*)a_RmPtr, sizeof(void*)))
        return nullptr;
    void* rm = *(void**)a_RmPtr;
    if (!rm || !skg::readable(rm, 0x30))
        return nullptr;
    return rm;
}

void release_unexposed_mod_db(void* db)
{
    if (!db || !skg::readable(db, 8))
        return;
    if (skg::vcall<int>(db, 0x10 / 4) != 1)
        return;
    skg::vcall<bool>(db, 0x1C / 4);       // Close
    skg::vcall<int>((uint8_t*)db + 4, 1); // Release -> 0: deleting dtor
}

// Mounts a single .package file into Spore's IResourceManager at `priority` (> 1000).
// Returns 2 on newly mounted, 1 if already mounted, 0 if IResourceManager not ready yet (defer), -1 on failure.
int mount_managed_dbpf_file(const std::wstring& full_path, int priority, std::string& err)
{
    if (full_path.empty()) {
        err = "Empty package path";
        return -1;
    }
    const std::wstring key = to_lower_w(full_path);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_mounted_mod_dbs.count(key))
            return 1;
    }
    if (!a_RmPtr || !a_OpNew || !a_DbCtor) {
        err = "ResourceManager symbols unavailable";
        return -1;
    }
    void* rm = get_resource_manager();
    if (!rm)
        return 0; // IResourceManager not initialized yet; defer to first tick outside Present()

    if (GetFileAttributesW(full_path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        err = "Package file not found: " + narrow_utf8(full_path);
        return -1;
    }

    void* db = skg::cdecl_call<void*>(a_OpNew, 0x388u, "SporeCoop mod pkg", 0, 0, 0, 0);
    if (!db || !skg::readable(db, 8)) {
        err = "Failed to allocate DatabasePackedFile";
        return -1;
    }
    skg::thiscall<void*>(a_DbCtor, db, (const wchar_t*)full_path.c_str(), (void*)nullptr);
    skg::vcall<int>((uint8_t*)db + 4, 0); // AddRef
    skg::vcall<bool>(db, 0x04 / 4);       // Initialize
    if (!skg::vcall<bool>(db, 0x18 / 4, 1, 6, false)) { // Open(read, default, not lazy)
        release_unexposed_mod_db(db);
        err = "DatabasePackedFile::Open failed for " + narrow_utf8(full_path);
        return -1;
    }
    bool reg_ok = false;
    {
        ModRmListLock lock(rm);
        reg_ok = skg::vcall<bool>(rm, 0x50 / 4, true, db, priority);
    }
    if (!reg_ok) {
        release_unexposed_mod_db(db);
        err = "IResourceManager::RegisterDatabase failed for " + narrow_utf8(full_path);
        return -1;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_mounted_mod_dbs[key] = db;
    }
    if (g_H && g_M)
        g_H->log(g_M, SK_INFO, "modsdk: mounted managed package '%s' (prio %d)", narrow_utf8(full_path).c_str(),
                 priority);
    return 2;
}

ModRecord* find_mod_by_id_locked(std::string_view id);

void mount_pending_managed_packages()
{
    if (!get_resource_manager()) {
        g_pending_pkg_mount.store(true, std::memory_order_release);
        return;
    }

    struct PkgWork {
        std::string id;
        std::vector<std::wstring> files;
        bool is_pure_package = false;
    };
    std::vector<PkgWork> work;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& m : g_mods) {
            if (!m->enabled || m->has_conflict || m->pkg_files_w.empty())
                continue;
            bool need_any = false;
            for (const auto& pf : m->pkg_files_w) {
                if (!g_mounted_mod_dbs.count(to_lower_w(pf))) {
                    need_any = true;
                    break;
                }
            }
            if (need_any)
                work.push_back({m->manifest.id, m->pkg_files_w,
                                m->manifest.kind == ModKind::Package || m->is_managed_pkg});
        }
    }

    bool any_deferred = false;
    bool any_newly_mounted = false;
    for (const auto& w : work) {
        bool all_ok = true;
        bool deferred = false;
        std::string first_err;
        for (const auto& pf : w.files) {
            int prio = 0;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                prio = kManagedPkgBasePrio + (++g_next_pkg_prio_off);
            }
            std::string err;
            int rc = mount_managed_dbpf_file(pf, prio, err);
            if (rc == 0) {
                deferred = true;
                any_deferred = true;
                break;
            }
            if (rc == 2)
                any_newly_mounted = true;
            if (rc < 0) {
                all_ok = false;
                if (first_err.empty())
                    first_err = err;
            }
        }
        if (deferred)
            continue;
        struct FailedHybridTeardown {
            ScModHandle handle = SC_MOD_HANDLE_INVALID;
            void(SC_CDECL *on_unload)(void) = nullptr;
            HMODULE module = nullptr;
            std::wstring shadow_path;
            std::string id;
        };
        FailedHybridTeardown fail_td{};
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_id_locked(w.id)) {
                if (all_ok) {
                    if (w.is_pure_package) {
                        rec->loaded = true;
                        rec->restart_needed = false;
                    }
                } else {
                    rec->load_failed = true;
                    rec->load_error = first_err.empty() ? "Failed to mount managed .package" : first_err;
                    rec->has_conflict = true;
                    rec->conflict_reason = rec->load_error;
                    rec->loaded = false;
                    if (rec->handle != SC_MOD_HANDLE_INVALID || rec->module != nullptr) {
                        fail_td.handle = rec->handle;
                        fail_td.on_unload = rec->on_unload;
                        fail_td.module = rec->module;
                        fail_td.shadow_path = rec->shadow_dll_w;
                        fail_td.id = rec->manifest.id;
                    }
                    if (g_H && g_M)
                        g_H->log(g_M, SK_WARN, "modsdk: %s: %s", rec->manifest.id.c_str(), rec->load_error.c_str());
                }
            }
        }
        // If a Hybrid mod's DLL was already loaded before its deferred .package mount failed,
        // tear down its hooks, tasks, property overrides, UPE audits, limits, and channels cleanly.
        if (fail_td.handle != SC_MOD_HANDLE_INVALID || fail_td.module != nullptr)
            teardown_loaded_mod(fail_td.handle, fail_td.on_unload, fail_td.module, fail_td.shadow_path, fail_td.id,
                                true);
    }
    g_pending_pkg_mount.store(any_deferred, std::memory_order_release);
    if (any_newly_mounted && g_ctx.on_package_mounted)
        g_ctx.on_package_mounted();
}

void mount_pending_packages_task(void*)
{
    g_pkg_mount_queued.store(false, std::memory_order_release);
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    mount_pending_managed_packages();
}

// ---------------------------------------------------------------- App::IPropManager Bridge Helpers

int32_t open_spore_prop_list(const ScResourceKey& key, void*& out_pl)
{
    out_pl = nullptr;
    if (!a_PropMgrGet || !a_GetPropList)
        return SC_ERR_UNSUPPORTED;
    void* pm = skg::cdecl_call<void*>(a_PropMgrGet);
    if (!pm || !skg::readable(pm, 0x10))
        return SC_ERR_UNSUPPORTED;
    void* pl = nullptr;
    bool ok = skg::thiscall<bool>(a_GetPropList, pm, key.instance, key.group, &pl);
    if (!ok || !pl || !skg::readable(pl, 0x38))
        return SC_ERR_NOT_FOUND;
    out_pl = pl;
    return SC_OK;
}

void release_spore_prop_list(void* pl)
{
    if (pl && skg::readable(pl, 4))
        skg::vcall<uint32_t>(pl, 1); // Release
}

// Probes whether `prop_id` is stored directly in `pl`'s own property vector (+0x18..+0x1C)
// as opposed to inherited from `mpParent` (+0x30) or absent. Also returns the App::Property
// storage flags (+0x10; bits 0x30 mark array/heap allocations) and type (+0x12).
bool probe_local_prop(void* pl, uint32_t prop_id, bool& out_local, uint16_t& out_type, uint16_t& out_flags,
                      uint32_t& out_bits)
{
    out_local = false;
    out_type = 0;
    out_flags = 0;
    out_bits = 0;
    if (!pl || !skg::readable(pl, 0x38))
        return false;
    void* prop_ptr = nullptr;
    if (!skg::vcall<bool>(pl, 0x24 / 4, prop_id, &prop_ptr) || !prop_ptr || !skg::readable(prop_ptr, 0x14))
        return false;
    const uintptr_t begin = skg::field<uintptr_t>(pl, 0x18);
    const uintptr_t end = skg::field<uintptr_t>(pl, 0x1C);
    const uintptr_t addr = reinterpret_cast<uintptr_t>(prop_ptr);
    out_local = (begin != 0u && end > begin && addr >= begin && addr < end);
    out_flags = *(const uint16_t*)((const uint8_t*)prop_ptr + 0x10);
    out_type = *(const uint16_t*)((const uint8_t*)prop_ptr + 0x12);
    out_bits = *(const uint32_t*)prop_ptr;
    return true;
}

std::vector<PropAuditEntry> collect_upe_audits_locked()
{
    std::vector<PropAuditEntry> out;
    out.reserve(g_upe_audits.size());
    for (const auto& oa : g_upe_audits)
        out.push_back(oa.entry);
    return out;
}

void remove_upe_audit_locked(ScModHandle owner, uint32_t group, uint32_t instance, uint32_t prop_id)
{
    g_upe_audits.erase(std::remove_if(g_upe_audits.begin(), g_upe_audits.end(),
                                      [&](const OwnedPropAudit& oa) {
                                          return oa.owner == owner && oa.entry.group == group &&
                                                 oa.entry.instance == instance && oa.entry.prop_id == prop_id;
                                      }),
                       g_upe_audits.end());
}

void remove_upe_audits_for_mod_locked(ScModHandle owner)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    g_upe_audits.erase(std::remove_if(g_upe_audits.begin(), g_upe_audits.end(),
                                      [owner](const OwnedPropAudit& oa) { return oa.owner == owner; }),
                       g_upe_audits.end());
}

void restore_props_for_mod(ScModHandle owner)
{
    if (owner == SC_MOD_HANDLE_INVALID)
        return;
    struct RestoreItem {
        ScResourceKey key;
        uint32_t prop_id = 0;
        bool existed_locally = false;
        uint16_t orig_type = 0;
        uint16_t orig_flags = 0;
        uint32_t orig_bits = 0;
    };
    std::vector<RestoreItem> to_restore;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_prop_saved.begin(); it != g_prop_saved.end();) {
            auto& owners = it->second.owners;
            owners.erase(std::remove(owners.begin(), owners.end(), owner), owners.end());
            remove_upe_audit_locked(owner, it->first.first.group, it->first.first.instance, it->first.second);
            if (owners.empty()) {
                to_restore.push_back({it->first.first, it->first.second, it->second.existed_locally,
                                      it->second.orig_type, it->second.orig_flags, it->second.orig_bits});
                it = g_prop_saved.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (const auto& item : to_restore) {
        void* pl = nullptr;
        if (open_spore_prop_list(item.key, pl) != SC_OK || !pl)
            continue;
        if (item.existed_locally && (item.orig_type == kPropTypeUInt32 || item.orig_type == kPropTypeFloat) &&
            (item.orig_flags & kPropFlagArrayOrHeapMask) == 0u) {
            SporeInlineProperty prop{};
            prop.data[0] = item.orig_bits;
            prop.flags = 0;
            prop.type = item.orig_type;
            skg::vcall<void>(pl, 0x14 / 4, item.prop_id, (const void*)&prop); // SetProperty
        } else if (!item.existed_locally) {
            skg::vcall<void>(pl, 0x18 / 4, item.prop_id); // RemoveProperty
        }
        release_spore_prop_list(pl);
    }
}

void on_entity_despawn_cb(uint32_t net_id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto it = g_entity_ext.begin(); it != g_entity_ext.end();) {
        it->second.erase(net_id);
        if (it->second.empty())
            it = g_entity_ext.erase(it);
        else
            ++it;
    }
}

// ---------------------------------------------------------------- Lifecycle & Player State Reset

void reset_session_state()
{
    struct OptNotify {
        std::shared_ptr<CallbackBox<ScOptionChangedFn>> cb;
        std::string key;
        int32_t val = 0;
    };
    std::vector<OptNotify> restored_opts;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_peer_manifests.clear();
        g_peer_reports.clear();
        g_host_policy = g_policy;
        g_net_limiter.clear();
        g_manifest_limiter.clear();
        g_sync_kv.clear();
        g_entity_ext.clear();
        g_session_tick = 0;
        g_session_started = false;
        modsdk_hooks::limit_clear_for_mod(kRemoteSyncOwner);

        // Reload local INI values for host_synced options so Guest solo play never inherits stale Host rules.
        for (auto& m : g_mods) {
            std::string sec = "mod." + m->manifest.id;
            for (auto& o : m->options) {
                if (!o.decl.host_synced)
                    continue;
                int32_t local_val = (g_H && g_M)
                                        ? g_H->config_int(g_M, sec.c_str(), ("opt." + o.decl.key).c_str(),
                                                          o.decl.default_val)
                                        : o.decl.default_val;
                local_val = clamp_option_value(o.decl, local_val);
                if (local_val != o.value) {
                    o.value = local_val;
                    if (o.cb && o.cb->fn)
                        restored_opts.push_back({o.cb, o.decl.key, local_val});
                }
            }
        }
    }
    modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
    for (const auto& n : restored_opts) {
        if (n.cb && n.cb->fn && !n.cb->removed.load(std::memory_order_acquire))
            n.cb->fn(n.cb->user, n.key.c_str(), n.val);
    }
}

size_t session_state_held()
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_peer_manifests.size() + g_peer_reports.size() + g_sync_kv.size() + g_entity_ext.size() +
           (g_session_started ? 1u : 0u);
}

void forget_player_state(uint8_t id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    g_peer_manifests.erase(id);
    g_peer_reports.erase(id);
    g_net_limiter.forget_peer(id);
    g_manifest_limiter.forget_peer(id);
}

size_t player_state_held(uint8_t id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_peer_manifests.count(id) + g_peer_reports.count(id);
}

SESSION_STATE("modsdk.session", nullptr, reset_session_state, session_state_held);
PLAYER_STATE("modsdk.player", forget_player_state, player_state_held);

// ---------------------------------------------------------------- KV Store Codec ("mod.<id>")

bool encode_kv_blob(const std::map<std::string, std::vector<uint8_t>>& kv, std::vector<uint8_t>& out)
{
    out.clear();
    pstore::Out w;
    uint16_t cnt = (uint16_t)std::min<size_t>(kv.size(), 65535u);
    w.u16(cnt);
    uint16_t written = 0;
    for (const auto& [k, v] : kv) {
        if (written >= cnt)
            break;
        size_t need = 1u + std::min<size_t>(k.size(), 255u) + 2u + v.size();
        if (w.d.size() + need > SC_STORE_MAX_MOD_BYTES)
            return false;
        w.str(k);
        w.u16((uint16_t)v.size());
        w.d.insert(w.d.end(), v.begin(), v.end());
        written++;
    }
    out = std::move(w.d);
    return out.size() <= SC_STORE_MAX_MOD_BYTES;
}

bool decode_kv_blob(const std::vector<uint8_t>& data, std::map<std::string, std::vector<uint8_t>>& out)
{
    out.clear();
    if (data.empty())
        return true;
    pstore::In r(data);
    uint16_t cnt = r.u16();
    if (!r.ok)
        return false;
    for (uint16_t i = 0; i < cnt; i++) {
        std::string k = r.str();
        uint16_t n = r.u16();
        if (!r.ok || r.p + n > data.size())
            return false;
        std::vector<uint8_t> v(data.begin() + r.p, data.begin() + r.p + n);
        r.p += n;
        out[std::move(k)] = std::move(v);
    }
    return r.end();
}

void hydrate_store_from_disk_locked()
{
    pstore::Store* st = store::world();
    uint32_t ser = store::serial();
    if (!st || ser == 0)
        return;
    if (ser == g_last_store_serial)
        return;
    g_last_store_serial = ser;
    for (const auto& [feat, rec] : st->wrecs) {
        if (feat.rfind("mod.", 0) != 0 || rec.ver != 1)
            continue;
        std::string mod_id = feat.substr(4);
        std::map<std::string, std::vector<uint8_t>> parsed;
        if (decode_kv_blob(rec.data, parsed)) {
            auto& dst = g_world_store_cache[mod_id];
            for (auto& [k, v] : parsed)
                dst.emplace(k, std::move(v));
        }
    }
    for (const auto& [pkey, player] : st->players) {
        for (const auto& [feat, rec] : player.recs) {
            if (feat.rfind("mod.", 0) != 0 || rec.ver != 1)
                continue;
            std::string mod_id = feat.substr(4);
            std::map<std::string, std::vector<uint8_t>> parsed;
            if (decode_kv_blob(rec.data, parsed)) {
                auto& dst = g_player_store_cache[mod_id][pkey];
                for (auto& [k, v] : parsed)
                    dst.emplace(k, std::move(v));
            }
        }
    }
}

void store_save_cb(pstore::Store& s, int64_t now)
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& [mod_id, kv] : g_world_store_cache) {
        std::string feat = store_feature_name(mod_id);
        if (feat.empty())
            continue;
        std::vector<uint8_t> blob;
        if (encode_kv_blob(kv, blob))
            s.put_world(feat, 1, std::move(blob));
    }
    for (const auto& [mod_id, pmap] : g_player_store_cache) {
        std::string feat = store_feature_name(mod_id);
        if (feat.empty())
            continue;
        for (const auto& [pkey, kv] : pmap) {
            std::vector<uint8_t> blob;
            if (encode_kv_blob(kv, blob)) {
                std::string pname = s.name_of(pkey);
                s.put(pkey, pname, feat, 1, std::move(blob), now, kv.empty());
            }
        }
    }
}

void store_adopt_cb(const std::string& from, const std::string& to)
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (auto& [mod_id, pmap] : g_player_store_cache) {
        auto it = pmap.find(from);
        if (it == pmap.end())
            continue;
        auto& dst = pmap[to];
        for (auto& [k, v] : it->second)
            dst[k] = std::move(v);
        pmap.erase(it);
    }
}

void store_opened_cb()
{
    std::lock_guard<std::mutex> lk(g_mu);
    hydrate_store_from_disk_locked();
}

static const bool g_store_reg = store::add({"modsdk", store_save_cb, store_adopt_cb, store_opened_cb, nullptr});

// ---------------------------------------------------------------- Lifecycle Fan-Out Hook

void on_lifecycle_event(const lifecycle::Ctx& c)
{
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    if (c.event == lifecycle::kSessionEnd) {
        modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
        if (modsdk_hooks::has_hooks(SC_HOOK_SESSION_END)) {
            ScEvSessionEnd ev{};
            ev.struct_size = sizeof(ev);
            ev.reason = c.path;
            modsdk_hooks::dispatch(SC_HOOK_SESSION_END, &ev);
        }
        return;
    }
    if (c.event == lifecycle::kWorldChange) {
        uint32_t prev_w = 0;
        uint32_t new_w = g_ctx.world ? g_ctx.world() : c.to_world;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_world_store_cache.clear();
            g_player_store_cache.clear();
            g_last_store_serial = 0;
            hydrate_store_from_disk_locked();
            prev_w = g_last_world_id;
            g_last_world_id = new_w;
        }
        std::string wname = g_ctx.world_name ? g_ctx.world_name() : std::string();
        if (modsdk_hooks::has_hooks(SC_HOOK_WORLD_CHANGE)) {
            ScEvWorldChange ev{};
            ev.struct_size = sizeof(ev);
            ev.prev_world_id = prev_w;
            ev.new_world_id = new_w;
            ev.new_world_name = wname.c_str();
            modsdk_hooks::dispatch(SC_HOOK_WORLD_CHANGE, &ev);
        }
        if (new_w != 0 && modsdk_hooks::has_hooks(SC_HOOK_WORLD_ENTER)) {
            ScEvWorldEnter ev{};
            ev.struct_size = sizeof(ev);
            ev.world_id = new_w;
            ev.stage = (uint32_t)stage_from_mode(g_ctx.mode ? g_ctx.mode() : 0u);
            ev.is_host = (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) ? 1u : 0u;
            ev.is_resumed = 0u;
            ev.world_name = wname.c_str();
            modsdk_hooks::dispatch(SC_HOOK_WORLD_ENTER, &ev);
        }
        return;
    }
    if (c.event == lifecycle::kPlayerJoin) {
        if (modsdk_hooks::has_hooks(SC_HOOK_PLAYER_JOIN)) {
            std::string pname = g_ctx.sess ? g_ctx.sess->name_of(c.player) : std::string();
            std::string pkey = g_ctx.sess ? g_ctx.sess->player_key(c.player) : std::string();
            bool has_m = false;
            net::ModHandshakeDigest dm{};
            if (g_ctx.sess)
                g_ctx.sess->peer_mods(c.player, has_m, dm);
            ScEvPlayerJoin ev{};
            ev.struct_size = sizeof(ev);
            ev.peer_id = c.player;
            ev.is_host = (c.player == 0) ? 1u : 0u;
            ev.has_mod_cap = has_m ? 1u : 0u;
            ev.player_name = pname.c_str();
            ev.player_key = pkey.c_str();
            modsdk_hooks::dispatch(SC_HOOK_PLAYER_JOIN, &ev);
        }
        return;
    }
    if (c.event == lifecycle::kPlayerLeave) {
        if (modsdk_hooks::has_hooks(SC_HOOK_PLAYER_LEAVE)) {
            std::string pkey = g_ctx.sess ? g_ctx.sess->player_key(c.player) : std::string();
            ScEvPlayerLeave ev{};
            ev.struct_size = sizeof(ev);
            ev.peer_id = c.player;
            ev.reason = 0u;
            ev.player_key = pkey.c_str();
            modsdk_hooks::dispatch(SC_HOOK_PLAYER_LEAVE, &ev);
        }
        return;
    }
}

LIFECYCLE_HOOK("modsdk.lifecycle",
               lifecycle::kSessionEnd | lifecycle::kWorldChange | lifecycle::kPlayerJoin | lifecycle::kPlayerLeave, 10,
               on_lifecycle_event, false);

// ---------------------------------------------------------------- SaveStrip Fan-Out

bool savestrip_obj_filter(void* obj, uint32_t noun)
{
    if (!modsdk_hooks::has_hooks(SC_HOOK_SAVE_STRIP_OBJ))
        return false;
    game::LiveRef ref = game::live_ref(obj, noun);
    ScEvSaveStripObj ev{};
    ev.struct_size = sizeof(ev);
    ev.noun = noun;
    ev.strip = 0u;
    ev.entity.serial = ref.serial;
    ev.entity.noun = ref.noun ? ref.noun : noun;
    ev.entity.raw_hint = (uintptr_t)obj;
    ScHookResult r = modsdk_hooks::dispatch(SC_HOOK_SAVE_STRIP_OBJ, &ev);
    return r == SC_HOOK_BLOCK || ev.strip != 0;
}

bool savestrip_key_filter(uint32_t key[3])
{
    if (!key || !modsdk_hooks::has_hooks(SC_HOOK_SAVE_STRIP_KEY))
        return false;
    ScEvSaveStripKey ev{};
    ev.struct_size = sizeof(ev);
    ev.key.instance = key[0];
    ev.key.type = key[1];
    ev.key.group = key[2];
    ev.rewritten = 0u;
    ScHookResult r = modsdk_hooks::dispatch(SC_HOOK_SAVE_STRIP_KEY, &ev);
    if (r == SC_HOOK_MODIFIED || ev.rewritten != 0) {
        key[0] = ev.key.instance;
        key[1] = ev.key.type;
        key[2] = ev.key.group;
        return true;
    }
    return false;
}

void savestrip_before_save()
{
    const bool is_auto = g_ctx.is_autosave_active && g_ctx.is_autosave_active();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_cur_save_was_autosave = is_auto;
    }
    if (!modsdk_hooks::has_hooks(SC_HOOK_SAVE_BEFORE))
        return;
    std::string wn = g_ctx.world_name ? g_ctx.world_name() : std::string();
    ScEvSaveBefore ev{};
    ev.struct_size = sizeof(ev);
    ev.world_id = g_ctx.world ? g_ctx.world() : 0u;
    ev.is_autosave = is_auto ? 1u : 0u;
    ev.is_host = (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) ? 1u : 0u;
    ev.world_name = wn.c_str();
    modsdk_hooks::dispatch(SC_HOOK_SAVE_BEFORE, &ev);
}

void savestrip_after_save(bool wrote)
{
    bool is_auto = g_ctx.is_autosave_active && g_ctx.is_autosave_active();
    {
        std::lock_guard<std::mutex> lk(g_mu);
        is_auto = is_auto || g_cur_save_was_autosave;
        g_cur_save_was_autosave = false;
    }
    if (!modsdk_hooks::has_hooks(SC_HOOK_SAVE_AFTER))
        return;
    std::string wn = g_ctx.world_name ? g_ctx.world_name() : std::string();
    ScEvSaveAfter ev{};
    ev.struct_size = sizeof(ev);
    ev.world_id = g_ctx.world ? g_ctx.world() : 0u;
    ev.wrote_ok = wrote ? 1u : 0u;
    ev.is_autosave = is_auto ? 1u : 0u;
    ev.world_name = wn.c_str();
    modsdk_hooks::dispatch(SC_HOOK_SAVE_AFTER, &ev);
}

// ---------------------------------------------------------------- Live 32-bit VA & 4GB/LAA Monitor

void poll_memory_status_now()
{
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof(m);
    GlobalMemoryStatusEx(&m);

    bool laa = false;
    HMODULE exe = GetModuleHandleW(nullptr);
    if (exe) {
        auto* base = reinterpret_cast<const uint8_t*>(exe);
        if (skg::readable(base, sizeof(IMAGE_DOS_HEADER))) {
            IMAGE_DOS_HEADER dos{};
            memcpy(&dos, base, sizeof(dos));
            if (dos.e_magic == IMAGE_DOS_SIGNATURE && dos.e_lfanew >= 0 && dos.e_lfanew <= 0x10000) {
                const uint8_t* nt_ptr = base + (size_t)dos.e_lfanew;
                if (skg::readable(nt_ptr, sizeof(IMAGE_NT_HEADERS32))) {
                    IMAGE_NT_HEADERS32 nt{};
                    memcpy(&nt, nt_ptr, sizeof(nt));
                    if (nt.Signature == IMAGE_NT_SIGNATURE)
                        laa = (nt.FileHeader.Characteristics & IMAGE_FILE_LARGE_ADDRESS_AWARE) != 0;
                }
            }
        }
    }

    // Walk free virtual address regions to compute largest contiguous free block (32-bit VA).
    uint64_t total_va = m.ullTotalVirtual;
    uint64_t largest_free = 0;
    uintptr_t addr = 0x00010000u;
    uintptr_t limit = total_va > 0xFFFF0000ull ? 0xFFFF0000u : (uintptr_t)total_va;
    MEMORY_BASIC_INFORMATION mbi{};
    for (int iter = 0; iter < 65536 && addr < limit; ++iter) {
        if (!VirtualQuery(reinterpret_cast<void*>(addr), &mbi, sizeof(mbi)) || mbi.RegionSize == 0)
            break;
        if (mbi.State == MEM_FREE && mbi.RegionSize > largest_free)
            largest_free = mbi.RegionSize;
        uintptr_t next = (uintptr_t)mbi.BaseAddress + mbi.RegionSize;
        if (next <= addr)
            break;
        addr = next;
    }

    ScMemoryStatus st{};
    st.struct_size = sizeof(st);
    st.total_va_mb = (uint32_t)(m.ullTotalVirtual >> 20);
    st.free_va_mb = (uint32_t)(m.ullAvailVirtual >> 20);
    st.used_va_mb = (uint32_t)((m.ullTotalVirtual - m.ullAvailVirtual) >> 20);
    st.largest_free_block_mb = (uint32_t)(largest_free >> 20);
    const bool has_4gb = laa || (st.total_va_mb >= 3072u);
    st.laa_enabled = has_4gb ? 1u : 0u;
    auto ui_mem = coop_ui::mods_layout::make_mem_health((int)st.used_va_mb, (int)st.total_va_mb, (int)st.free_va_mb,
                                                        (int)st.largest_free_block_mb, has_4gb);
    st.severity = (uint32_t)ui_mem.severity;

    std::lock_guard<std::mutex> lk(g_mu);
    g_mem_status = st;
}

// ---------------------------------------------------------------- Registry Lookups (caller holds g_mu)

ModRecord* find_mod_by_handle_locked(ScModHandle h)
{
    if (h == SC_MOD_HANDLE_INVALID)
        return nullptr;
    for (auto& m : g_mods)
        if (m->handle == h)
            return m.get();
    return nullptr;
}

ModRecord* find_mod_by_id_locked(std::string_view id)
{
    for (auto& m : g_mods)
        if (m->manifest.id == id)
            return m.get();
    return nullptr;
}

ModRecord* find_mod_by_hash_locked(uint32_t id_hash)
{
    for (auto& m : g_mods)
        if (m->id_hash == id_hash)
            return m.get();
    return nullptr;
}

// ---------------------------------------------------------------- INI Config Helpers

void load_ini_prefs_locked()
{
    g_disabled_ids.clear();
    g_policy = MismatchPolicy::Warn;
    if (!g_H || !g_M)
        return;
    char pol[64] = {};
    g_H->config_str(g_M, "mods", "policy", "warn", pol, sizeof pol);
    MismatchPolicy parsed = MismatchPolicy::Warn;
    if (parse_mismatch_policy(pol, parsed))
        g_policy = parsed;

    char dis[2048] = {};
    g_H->config_str(g_M, "mods", "disabled", "", dis, sizeof dis);
    std::string_view sv(dis);
    size_t i = 0;
    while (i < sv.size()) {
        size_t j = sv.find(',', i);
        if (j == std::string_view::npos)
            j = sv.size();
        std::string_view tok = sv.substr(i, j - i);
        while (!tok.empty() && std::isspace((unsigned char)tok.front()))
            tok.remove_prefix(1);
        while (!tok.empty() && std::isspace((unsigned char)tok.back()))
            tok.remove_suffix(1);
        if (!tok.empty())
            g_disabled_ids.insert(std::string(tok));
        i = j + 1;
    }
}

void persist_disabled_ids_locked()
{
    if (!g_H || !g_M || !sk_host_has(g_H, config_set_str))
        return;
    std::string csv;
    for (const auto& id : g_disabled_ids) {
        if (!csv.empty())
            csv += ',';
        csv += id;
    }
    g_H->config_set_str(g_M, "mods", "disabled", csv.c_str());
}

void persist_policy_locked()
{
    if (!g_H || !g_M || !sk_host_has(g_H, config_set_str))
        return;
    g_H->config_set_str(g_M, "mods", "policy", mismatch_policy_name(g_policy));
}

int32_t clamp_option_value(const ModOptionDecl& d, int32_t val)
{
    if (d.kind == ModOptionKind::Toggle)
        return val != 0 ? 1 : 0;
    if (d.kind == ModOptionKind::Choice) {
        int32_t hi = d.choices.empty() ? 0 : (int32_t)(d.choices.size() - 1u);
        return std::clamp(val, 0, hi);
    }
    int32_t lo = std::min(d.min_val, d.max_val);
    int32_t hi = std::max(d.min_val, d.max_val);
    return std::clamp(val, lo, hi);
}

void init_options_from_manifest_locked(ModRecord& rec)
{
    std::string sec = "mod." + rec.manifest.id;
    for (const auto& decl : rec.manifest.options) {
        bool exists = false;
        for (const auto& o : rec.options) {
            if (o.decl.key == decl.key) {
                exists = true;
                break;
            }
        }
        if (exists)
            continue;
        OptionRuntime rt;
        rt.decl = decl;
        rt.tooltip = decl.tooltip;
        std::string k = "opt." + decl.key;
        int32_t val = decl.default_val;
        if (g_H && g_M)
            val = g_H->config_int(g_M, sec.c_str(), k.c_str(), decl.default_val);
        rt.value = clamp_option_value(decl, val);
        rec.options.push_back(std::move(rt));
    }
}

// ---------------------------------------------------------------- Safe Mod Task Queue

void mod_task_run(void* raw)
{
    auto* box = static_cast<ModTaskBox*>(raw);
    if (!box)
        return;
    ScTaskFn fn = nullptr;
    void* user = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        if (!box->claimed) {
            box->claimed = true;
            box->in_flight = true;
            fn = box->fn;
            user = box->user;
            box->fn = nullptr;
            // Keep `box` inside g_pending_tasks until mod_task_destroy runs so cancel_tasks_for_mod
            // never misses an in-flight or post-run task before FreeLibrary().
        }
    }
    if (fn)
        fn(user);

    ScDestroyFn deferred_destroy = nullptr;
    void* deferred_user = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        box->in_flight = false;
        if (box->cancelled && box->destroy) {
            deferred_destroy = box->destroy;
            deferred_user = box->user;
            box->destroy = nullptr;
            auto it = std::find(g_pending_tasks.begin(), g_pending_tasks.end(), box);
            if (it != g_pending_tasks.end())
                g_pending_tasks.erase(it);
        }
    }
    if (deferred_destroy)
        deferred_destroy(deferred_user);
}

void mod_task_destroy(void* raw)
{
    auto* box = static_cast<ModTaskBox*>(raw);
    if (!box)
        return;
    ScDestroyFn destroy = nullptr;
    void* user = nullptr;
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        destroy = box->destroy;
        user = box->user;
        box->fn = nullptr;
        box->destroy = nullptr;
        auto it = std::find(g_pending_tasks.begin(), g_pending_tasks.end(), box);
        if (it != g_pending_tasks.end())
            g_pending_tasks.erase(it);
    }
    if (destroy)
        destroy(user);
    delete box;
}

void mod_task_run_and_destroy(void* raw)
{
    mod_task_run(raw);
    mod_task_destroy(raw);
}

void cancel_tasks_for_mod(ScModHandle owner)
{
    std::vector<std::pair<ScDestroyFn, void*>> to_destroy;
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        for (auto it = g_pending_tasks.begin(); it != g_pending_tasks.end();) {
            ModTaskBox* box = *it;
            if (box->owner == owner) {
                box->claimed = true;
                box->cancelled = true;
                box->fn = nullptr;
                if (!box->in_flight) {
                    if (box->destroy) {
                        to_destroy.push_back({box->destroy, box->user});
                        box->destroy = nullptr;
                    }
                    it = g_pending_tasks.erase(it);
                } else {
                    // Currently executing on stack: mod_task_run will run destroy(user) as soon as fn returns.
                    ++it;
                }
            } else {
                ++it;
            }
        }
    }
    for (auto& [d, u] : to_destroy)
        d(u);
}

// ---------------------------------------------------------------- ScModApi Implementation

extern const ScModApi g_api;

// ---- Domain 1: Manifest, Registration, Claims & Query ----

int32_t SC_CDECL api_register_mod(const ScModInfo* info, const ScModDescriptor* desc, ScModHandle* out_handle)
{
    if (!info || !out_handle || !SC_STRUCT_HAS(info, ScModInfo, id) || !info->id || !is_valid_mod_id(info->id))
        return SC_ERR_INVALID_ARG;
    if (info->abi_version == 0 || info->abi_version > SC_MOD_ABI_VERSION)
        return SC_ERR_UNSUPPORTED;
    *out_handle = SC_MOD_HANDLE_INVALID;

    // Validate minimum SporeCoop version if provided.
    std::string min_coop_ver;
    if (desc && SC_STRUCT_HAS(desc, ScModDescriptor, min_coop_version) && desc->min_coop_version &&
        *desc->min_coop_version) {
        min_coop_ver = desc->min_coop_version;
        if (!version_satisfies(COOP_VERSION, min_coop_ver))
            return SC_ERR_UNSUPPORTED;
    }

    std::lock_guard<std::mutex> lk(g_mu);
    if (find_mod_by_id_locked(info->id) != nullptr)
        return SC_ERR_ALREADY_EXISTS;

    // Validate required dependencies against currently loaded mods.
    std::vector<ModDependency> deps;
    if (desc && SC_STRUCT_HAS(desc, ScModDescriptor, dep_ids) && desc->dep_ids && desc->dep_count > 0) {
        const bool has_min_vers =
            SC_STRUCT_HAS(desc, ScModDescriptor, dep_min_versions) && desc->dep_min_versions != nullptr;
        for (uint32_t i = 0; i < desc->dep_count; i++) {
            if (!desc->dep_ids[i] || !*desc->dep_ids[i])
                continue;
            ModDependency dep;
            dep.id = desc->dep_ids[i];
            if (has_min_vers && desc->dep_min_versions[i])
                dep.min_version = desc->dep_min_versions[i];
            ModRecord* target = find_mod_by_id_locked(dep.id);
            if (!target || !target->enabled || !target->loaded)
                return SC_ERR_NOT_FOUND;
            if (!dep.min_version.empty() && !version_satisfies(target->manifest.version, dep.min_version))
                return SC_ERR_CONFLICT;
            deps.push_back(std::move(dep));
        }
    }

    // Enforce exclusive claims case-insensitively against currently loaded mods.
    std::vector<std::string> claims;
    if (desc && SC_STRUCT_HAS(desc, ScModDescriptor, claims) && desc->claims) {
        for (uint32_t i = 0; i < desc->claim_count; i++) {
            if (!desc->claims[i] || !*desc->claims[i])
                continue;
            std::string cl = to_lower_ascii(desc->claims[i]);
            for (const auto& existing : g_mods) {
                if (!existing->enabled || !existing->loaded)
                    continue;
                for (const auto& ecl : existing->manifest.claims) {
                    if (to_lower_ascii(ecl) == cl) {
                        g_hook_collisions++;
                        return SC_ERR_CONFLICT;
                    }
                }
            }
            claims.push_back(std::move(cl));
        }
    }

    const char* info_name = (SC_STRUCT_HAS(info, ScModInfo, name) && info->name && *info->name) ? info->name : info->id;
    const char* info_ver =
        (SC_STRUCT_HAS(info, ScModInfo, version) && info->version && *info->version) ? info->version : "0.0.0";
    const char* info_author = (SC_STRUCT_HAS(info, ScModInfo, author) && info->author) ? info->author : "";
    const char* info_desc = (SC_STRUCT_HAS(info, ScModInfo, description) && info->description) ? info->description : "";
    const uint32_t info_kind = SC_STRUCT_HAS(info, ScModInfo, kind) ? info->kind : (uint32_t)ModKind::ModApiBridge;
    const uint32_t info_tier = SC_STRUCT_HAS(info, ScModInfo, tier) ? info->tier : (uint32_t)ModTier::ClientOnly;
    const uint32_t info_flags = SC_STRUCT_HAS(info, ScModInfo, flags) ? info->flags : 0u;
    void(SC_CDECL * info_on_unload)(void) =
        SC_STRUCT_HAS(info, ScModInfo, on_unload) ? info->on_unload : nullptr;

    auto rec = std::make_unique<ModRecord>();
    rec->handle = g_next_mod_handle++;
    rec->manifest.id = info->id;
    rec->manifest.name = info_name;
    rec->manifest.version = info_ver;
    rec->manifest.author = info_author;
    rec->manifest.description = info_desc;
    rec->manifest.kind = info_kind <= (uint32_t)ModKind::ExternalLoader ? (ModKind)info_kind : ModKind::ModApiBridge;
    rec->manifest.tier = info_tier <= (uint32_t)ModTier::GameplaySync ? (ModTier)info_tier : ModTier::ClientOnly;
    rec->manifest.claims = std::move(claims);
    rec->manifest.dependencies = std::move(deps);
    rec->manifest.min_coop_version = std::move(min_coop_ver);

    rec->id_hash = mod_id_hash(rec->manifest.id);
    rec->flags = info_flags;
    rec->on_unload = info_on_unload;
    rec->is_bridge = true;
    rec->enabled = true;
    rec->loaded = true;
    rec->toggleable = false;
    rec->path_hint = "ModAPI Bridge";
    rec->content_hash64 =
        (desc && SC_STRUCT_HAS(desc, ScModDescriptor, content_hash64) && desc->content_hash64 != 0)
            ? desc->content_hash64
            : fnv1a_64_str(rec->manifest.id + "@" + rec->manifest.version);
    rec->load_order_index = ++g_load_seq;

    ScModHandle h = rec->handle;
    modsdk_hooks::set_mod_id(h, rec->manifest.id.c_str());
    g_mods.push_back(std::move(rec));
    *out_handle = h;
    if (g_H && g_M)
        g_H->log(g_M, SK_INFO, "modsdk: bridge mod registered '%s' v%s", info->id, info_ver);
    return SC_OK;
}

struct DroppedCallbacks {
    std::vector<std::shared_ptr<CallbackBox<ScNetRecvFn>>> channels;
    std::vector<std::shared_ptr<CallbackBox<ScSyncKvFn>>> kv_subs;
    std::vector<std::shared_ptr<CallbackBox<ScExtStateFn>>> ext_subs;
    std::vector<std::shared_ptr<CallbackBox<ScHotkeyFn>>> hotkeys;
    std::vector<std::shared_ptr<CallbackBox<ScOptionChangedFn>>> options;
    std::vector<std::shared_ptr<CallbackBox<ScDiagContextFn>>> diags;
};

void cleanup_mod_resources_locked(ScModHandle owner, DroppedCallbacks& dropped)
{
    for (auto it = g_channels.begin(); it != g_channels.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.channels.push_back(std::move(it->cb));
            }
            it = g_channels.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_kv_subs.begin(); it != g_kv_subs.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.kv_subs.push_back(std::move(it->cb));
            }
            it = g_kv_subs.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_ext_subs.begin(); it != g_ext_subs.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.ext_subs.push_back(std::move(it->cb));
            }
            it = g_ext_subs.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_hotkeys.begin(); it != g_hotkeys.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.hotkeys.push_back(std::move(it->cb));
            }
            it = g_hotkeys.erase(it);
        } else {
            ++it;
        }
    }
    g_hotkey_count.store((uint32_t)g_hotkeys.size(), std::memory_order_release);
    remove_upe_audits_for_mod_locked(owner);
    if (ModRecord* rec = find_mod_by_handle_locked(owner)) {
        for (auto& o : rec->options) {
            if (o.cb) {
                o.cb->removed.store(true, std::memory_order_release);
                dropped.options.push_back(std::move(o.cb));
            }
        }
        if (rec->diag_cb) {
            rec->diag_cb->removed.store(true, std::memory_order_release);
            dropped.diags.push_back(std::move(rec->diag_cb));
        }
        rec->inhibit_autosave = false;
        rec->inhibit_reason.clear();
        rec->hud_lines.clear();
    }
}

void teardown_loaded_mod(ScModHandle handle, void(SC_CDECL *on_unload)(void), HMODULE module,
                         const std::wstring& shadow_path, const std::string& id, bool clear_record_fields)
{
    // P0-4: Query sporecoop_mod_can_unload BEFORE on_unload() (so C++ ModBase::can_unload()
    // is still readable before detach/reset) AND again after on_unload().
    ScModCanUnloadFn can_fn = nullptr;
    bool allow_free = true;
    if (module) {
        can_fn = reinterpret_cast<ScModCanUnloadFn>(
            reinterpret_cast<void*>(GetProcAddress(module, SC_MOD_CAN_UNLOAD_SYMBOL)));
        if (can_fn && can_fn() == 0)
            allow_free = false;
    }

    if (handle != SC_MOD_HANDLE_INVALID) {
        cancel_tasks_for_mod(handle);
        modsdk_hooks::clear_mod(handle);
        restore_props_for_mod(handle);
        {
            DroppedCallbacks dropped;
            std::lock_guard<std::mutex> lk(g_mu);
            cleanup_mod_resources_locked(handle, dropped);
        }
    }
    if (on_unload)
        on_unload();
    if (allow_free && can_fn && can_fn() == 0)
        allow_free = false;

    // Clean anything created or re-registered during on_unload().
    if (handle != SC_MOD_HANDLE_INVALID) {
        cancel_tasks_for_mod(handle);
        modsdk_hooks::clear_mod(handle);
        restore_props_for_mod(handle);
        {
            DroppedCallbacks dropped;
            std::lock_guard<std::mutex> lk(g_mu);
            cleanup_mod_resources_locked(handle, dropped);
            if (clear_record_fields) {
                if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                    rec->handle = SC_MOD_HANDLE_INVALID;
                    rec->on_unload = nullptr;
                    rec->module = nullptr;
                    rec->shadow_dll_w.clear();
                    rec->img_base = 0;
                    rec->img_size = 0;
                    rec->loaded = false;
                }
            }
        }
    }
    if (module) {
        if (allow_free) {
            FreeLibrary(module);
            if (!shadow_path.empty())
                DeleteFileW(shadow_path.c_str());
        } else if (g_H && g_M) {
            g_H->log(g_M, SK_INFO,
                     "modsdk: skipping FreeLibrary for '%s' (sporecoop_mod_can_unload returned 0)",
                     id.c_str());
        }
    }
}

int32_t SC_CDECL api_unregister_mod(ScModHandle self)
{
    if (self == SC_MOD_HANDLE_INVALID)
        return SC_ERR_INVALID_ARG;
    cancel_tasks_for_mod(self);
    modsdk_hooks::clear_mod(self);
    restore_props_for_mod(self);
    DroppedCallbacks dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cleanup_mod_resources_locked(self, dropped);
        for (auto it = g_mods.begin(); it != g_mods.end(); ++it) {
            if ((*it)->handle == self) {
                found = true;
                if ((*it)->is_bridge)
                    g_mods.erase(it);
                else {
                    (*it)->loaded = false;
                    (*it)->handle = SC_MOD_HANDLE_INVALID;
                }
                break;
            }
        }
    }
    // `dropped` releases outside g_mu so destroy(user) never runs under lock.
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

uint32_t SC_CDECL api_get_mod_count(void)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return (uint32_t)g_mods.size();
}

void fill_query_info(const ModRecord& rec, ScModQueryInfo* out)
{
    uint32_t sz = std::min<uint32_t>(out->struct_size, (uint32_t)sizeof(*out));
    memset(out, 0, sizeof(*out));
    out->struct_size = sz;
    out->kind = (uint32_t)rec.manifest.kind;
    out->tier = (uint32_t)rec.manifest.tier;
    out->flags = rec.flags;
    out->content_hash64 = rec.content_hash64;
    out->enabled = rec.enabled ? 1u : 0u;
    out->loaded = rec.loaded ? 1u : 0u;
    out->has_conflict = rec.has_conflict ? 1u : 0u;
    out->restart_needed = rec.restart_needed ? 1u : 0u;
    copy_str_trunc(out->id, sizeof(out->id), rec.manifest.id);
    copy_str_trunc(out->name, sizeof(out->name), rec.manifest.name);
    copy_str_trunc(out->version, sizeof(out->version), rec.manifest.version);
    copy_str_trunc(out->author, sizeof(out->author), rec.manifest.author);
}

int32_t SC_CDECL api_get_mod_at(uint32_t index, ScModQueryInfo* out_info)
{
    if (!out_info || out_info->struct_size < sizeof(ScModQueryInfo))
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    if (index >= g_mods.size())
        return SC_ERR_NOT_FOUND;
    fill_query_info(*g_mods[index], out_info);
    return SC_OK;
}

int32_t SC_CDECL api_find_mod(const char* mod_id, ScModQueryInfo* out_info)
{
    if (!mod_id || !out_info || out_info->struct_size < sizeof(ScModQueryInfo))
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* rec = find_mod_by_id_locked(mod_id);
    if (!rec)
        return SC_ERR_NOT_FOUND;
    fill_query_info(*rec, out_info);
    return SC_OK;
}

int32_t SC_CDECL api_peer_mod_status(uint32_t peer_id, const char* mod_id, ScPeerModInfo* out_info)
{
    if (peer_id >= SC_MAX_PLAYERS || !mod_id || !out_info || out_info->struct_size < sizeof(ScPeerModInfo))
        return SC_ERR_INVALID_ARG;
    uint32_t sz = std::min<uint32_t>(out_info->struct_size, (uint32_t)sizeof(*out_info));
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sz;
    out_info->peer_id = peer_id;

    const bool peer_is_host_from_guest =
        g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() != net::Role::Host && peer_id == 0u;

    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_peer_reports.find((uint8_t)peer_id);
    if (it == g_peer_reports.end()) {
        out_info->state = SC_PEER_MOD_UNKNOWN;
        return SC_OK;
    }
    for (const auto& d : it->second.entries) {
        if (d.id == mod_id) {
            out_info->peer_tier = (uint32_t)d.tier;
            // On a Guest querying Host (peer 0), g_peer_reports[0] was computed as diff(host, local),
            // so Host's own version/hash live in host_* and Missing/Extra are inverted relative to local.
            out_info->peer_hash64 = peer_is_host_from_guest ? d.host_hash64 : d.peer_hash64;
            copy_str_trunc(out_info->peer_version, sizeof(out_info->peer_version),
                           peer_is_host_from_guest ? d.host_version : d.peer_version);
            PeerModStatus eff = d.status;
            if (peer_is_host_from_guest) {
                if (eff == PeerModStatus::Missing)
                    eff = PeerModStatus::Extra;
                else if (eff == PeerModStatus::Extra)
                    eff = PeerModStatus::Missing;
            }
            switch (eff) {
            case PeerModStatus::Matched:         out_info->state = SC_PEER_MOD_MATCHED; break;
            case PeerModStatus::Missing:         out_info->state = SC_PEER_MOD_MISSING; break;
            case PeerModStatus::Extra:           out_info->state = SC_PEER_MOD_EXTRA; break;
            case PeerModStatus::VersionMismatch: out_info->state = SC_PEER_MOD_VERSION_MISMATCH; break;
            case PeerModStatus::HashMismatch:    out_info->state = SC_PEER_MOD_HASH_MISMATCH; break;
            case PeerModStatus::ClientOnly:      out_info->state = SC_PEER_MOD_CLIENT_ONLY; break;
            }
            return SC_OK;
        }
    }
    out_info->state = SC_PEER_MOD_UNKNOWN;
    return SC_OK;
}

// ---- Domain 2: Session, Roster, Authority & Stage ----

int32_t SC_CDECL api_get_session_info(ScSessionInfo* out_info)
{
    if (!out_info || out_info->struct_size < sizeof(ScSessionInfo))
        return SC_ERR_INVALID_ARG;
    uint32_t sz = std::min<uint32_t>(out_info->struct_size, (uint32_t)sizeof(*out_info));
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sz;

    net::Session* s = g_ctx.sess;
    if (s && s->connected()) {
        out_info->in_session = 1u;
        out_info->role = s->role() == net::Role::Host ? SC_ROLE_HOST : SC_ROLE_GUEST;
        out_info->local_peer_id = s->my_id();
        out_info->peer_count = (uint32_t)s->players().size();
    } else {
        out_info->in_session = 0u;
        out_info->role = SC_ROLE_SOLO;
        out_info->local_peer_id = SC_PEER_INVALID;
        out_info->peer_count = 1u;
    }
    uint32_t raw_m = g_ctx.mode ? g_ctx.mode() : 0u;
    out_info->raw_mode_id = raw_m;
    out_info->stage = (uint32_t)stage_from_mode(raw_m);
    out_info->world_id = g_ctx.world ? g_ctx.world() : 0u;
    out_info->is_rivals = (g_ctx.is_rivals && g_ctx.is_rivals()) ? 1u : 0u;
    out_info->paused = (g_ctx.is_paused && g_ctx.is_paused()) ? 1u : 0u;
    if (g_ctx.world_name)
        copy_str_trunc(out_info->world_name, sizeof(out_info->world_name), g_ctx.world_name());
    {
        std::lock_guard<std::mutex> lk(g_mu);
        out_info->mismatch_policy = (uint32_t)g_policy;
        out_info->session_tick = g_session_tick;
    }
    return SC_OK;
}

uint32_t SC_CDECL api_get_peer_count(void)
{
    if (!g_ctx.sess || !g_ctx.sess->connected())
        return 1u;
    return (uint32_t)g_ctx.sess->players().size();
}

int32_t SC_CDECL api_get_peer_info(uint32_t index, ScPeerInfo* out_info)
{
    if (!out_info || out_info->struct_size < sizeof(ScPeerInfo))
        return SC_ERR_INVALID_ARG;
    uint32_t sz = std::min<uint32_t>(out_info->struct_size, (uint32_t)sizeof(*out_info));
    memset(out_info, 0, sizeof(*out_info));
    out_info->struct_size = sz;

    if (!g_ctx.sess || !g_ctx.sess->connected()) {
        if (index != 0)
            return SC_ERR_NOT_FOUND;
        out_info->peer_id = 0u;
        out_info->raw_mode_id = g_ctx.mode ? g_ctx.mode() : 0u;
        out_info->stage = (uint32_t)stage_from_mode(out_info->raw_mode_id);
        out_info->place_id = g_ctx.world ? g_ctx.world() : 0u;
        out_info->is_host = 1u;
        out_info->is_local = 1u;
        out_info->connected = 1u;
        out_info->has_mod_cap = 1u;
        if (g_ctx.my_name)
            copy_str_trunc(out_info->name, sizeof(out_info->name), g_ctx.my_name());
        copy_str_trunc(out_info->player_key, sizeof(out_info->player_key), "host");
        return SC_OK;
    }
    auto pls = g_ctx.sess->players();
    if (index >= pls.size())
        return SC_ERR_NOT_FOUND;
    const auto& p = pls[index];
    out_info->peer_id = p.id;
    out_info->is_host = p.id == 0 ? 1u : 0u;
    out_info->is_local = p.id == g_ctx.sess->my_id() ? 1u : 0u;
    out_info->connected = 1u;
    if (out_info->is_local) {
        out_info->raw_mode_id = g_ctx.mode ? g_ctx.mode() : 0u;
        out_info->stage = (uint32_t)stage_from_mode(out_info->raw_mode_id);
        out_info->place_id = g_ctx.world ? g_ctx.world() : 0u;
        out_info->has_mod_cap = 1u;
    } else {
        int rtt = g_ctx.sess->rtt_of(p.id);
        out_info->rtt_ms = rtt > 0 ? (uint32_t)rtt : 0u;
        if (g_ctx.peer_live_state) {
            PeerLiveState ls = g_ctx.peer_live_state(p.id);
            if (ls.has_state) {
                out_info->raw_mode_id = ls.raw_mode_id;
                out_info->stage = (uint32_t)stage_from_mode(ls.raw_mode_id);
                out_info->place_id = ls.place_id;
            }
        }
        bool has_m = false;
        net::ModHandshakeDigest dm{};
        if (g_ctx.sess->role() == net::Role::Host)
            g_ctx.sess->peer_mods(p.id, has_m, dm);
        else if (p.id == 0)
            g_ctx.sess->host_mods(has_m, dm);
        if (!has_m) {
            std::lock_guard<std::mutex> lk(g_mu);
            has_m = g_peer_manifests.count(p.id) > 0;
        }
        out_info->has_mod_cap = has_m ? 1u : 0u;
    }
    copy_str_trunc(out_info->name, sizeof(out_info->name), p.name);
    std::string pkey = store::key_of(p.id);
    if (pkey.empty())
        pkey = g_ctx.sess->player_key(p.id);
    copy_str_trunc(out_info->player_key, sizeof(out_info->player_key), pkey);
    return SC_OK;
}

int32_t SC_CDECL api_get_local_player_key(char* out_buf, uint32_t buf_cap)
{
    std::string key = "host";
    if (g_ctx.sess && g_ctx.sess->connected()) {
        std::string sk = store::key_of(g_ctx.sess->my_id());
        key = !sk.empty() ? sk : g_ctx.sess->player_key(g_ctx.sess->my_id());
    }
    if (out_buf && buf_cap > 0)
        copy_str_trunc(out_buf, buf_cap, key);
    return (int32_t)key.size();
}

uint8_t SC_CDECL api_is_host(void)
{
    return (g_ctx.sess && g_ctx.sess->role() == net::Role::Host && g_ctx.sess->connected()) ? 1u : 0u;
}

uint8_t SC_CDECL api_is_solo(void)
{
    return (!g_ctx.sess || !g_ctx.sess->connected()) ? 1u : 0u;
}

uint32_t SC_CDECL api_current_stage(void)
{
    return (uint32_t)stage_from_mode(g_ctx.mode ? g_ctx.mode() : 0u);
}

uint8_t SC_CDECL api_is_rivals_mode(void)
{
    return (g_ctx.is_rivals && g_ctx.is_rivals()) ? 1u : 0u;
}

// ---- Domain 3: Namespaced Custom Net & Sync Config ----

int32_t SC_CDECL api_net_register_channel(ScModHandle self, const char* channel_name, uint32_t flags,
                                          ScChannelId* out_channel)
{
    if (!channel_name || !*channel_name || !out_channel)
        return SC_ERR_INVALID_ARG;
    std::string_view nm(channel_name);
    if (nm.size() > wire::mods::kMaxChannelNameLen)
        return SC_ERR_INVALID_ARG;

    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;

    size_t mod_ch_count = 0;
    for (const auto& ch : g_channels) {
        if (ch.owner == self) {
            mod_ch_count++;
            if (ch.name == nm)
                return SC_ERR_ALREADY_EXISTS;
        }
    }
    if (mod_ch_count >= wire::mods::kMaxChannelsPerEntry)
        return SC_ERR_LIMIT_REACHED;

    uint16_t cid = channel_id_from_name(nm);
    for (int tries = 0; tries < 65535; tries++) {
        bool clash = false;
        for (const auto& ch : g_channels) {
            if (ch.owner == self && ch.id == cid) {
                clash = true;
                break;
            }
        }
        if (!clash)
            break;
        cid = (uint16_t)(cid + 1u);
        if (cid == 0)
            cid = 1u;
    }

    ChannelRuntime cr;
    cr.id = cid;
    cr.owner = self;
    cr.mod_id_hash = mod->id_hash;
    cr.name = std::string(nm);
    cr.flags = flags;
    g_channels.push_back(std::move(cr));
    *out_channel = cid;
    return SC_OK;
}

int32_t SC_CDECL api_net_unregister_channel(ScModHandle self, ScChannelId channel)
{
    std::shared_ptr<CallbackBox<ScNetRecvFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_channels.begin(); it != g_channels.end(); ++it) {
            if (it->owner == self && it->id == channel) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_channels.erase(it);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

int32_t SC_CDECL api_net_set_handler(ScModHandle self, ScChannelId channel, ScNetRecvFn fn, void* user,
                                     ScDestroyFn destroy)
{
    std::shared_ptr<CallbackBox<ScNetRecvFn>> old_cb;
    std::shared_ptr<CallbackBox<ScNetRecvFn>> new_cb;
    if (fn)
        new_cb = std::make_shared<CallbackBox<ScNetRecvFn>>(fn, user, destroy);
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& ch : g_channels) {
            if (ch.owner == self && ch.id == channel) {
                if (ch.cb) {
                    ch.cb->removed.store(true, std::memory_order_release);
                    old_cb = std::move(ch.cb);
                }
                ch.cb = std::move(new_cb);
                found = true;
                break;
            }
        }
    }
    if (!found) {
        if (new_cb)
            new_cb->destroy = nullptr; // caller retains ownership on error return
        return SC_ERR_NOT_FOUND;
    }
    if (!fn && destroy)
        destroy(user); // P2-8: never silently leak destroy when clearing handler with fn == nullptr
    return SC_OK;
}

int32_t send_mod_net_impl(ScModHandle self, ScChannelId channel, uint8_t route_flag, uint8_t target_peer,
                          uint16_t opcode, const void* data, uint32_t len, uint32_t send_flags)
{
    if (!g_ctx.sess || !g_ctx.sess->connected())
        return SC_ERR_NOT_IN_SESSION;
    if (len > 0 && !data)
        return SC_ERR_INVALID_ARG;
    const bool unreliable = (send_flags & SC_NET_SEND_UNRELIABLE) != 0;
    const size_t max_len = unreliable ? SC_NET_MAX_UNRELIABLE_BYTES : SC_NET_MAX_RELIABLE_BYTES;
    if (len > max_len)
        return SC_ERR_TOO_LARGE;

    uint32_t mod_hash = 0;
    uint32_t ch_flags = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        bool found = false;
        for (const auto& ch : g_channels) {
            if (ch.owner == self && ch.id == channel) {
                mod_hash = ch.mod_id_hash;
                ch_flags = ch.flags;
                found = true;
                break;
            }
        }
        if (!found)
            return SC_ERR_NOT_FOUND;
    }

    const bool is_host = g_ctx.sess->role() == net::Role::Host;
    if ((ch_flags & SC_NET_CH_HOST_ONLY_SEND) && !is_host)
        return SC_ERR_PERMISSION;

    // P0-2: Enforce channel SC_NET_CH_RELIABLE / SC_NET_CH_UNRELIABLE flags against send_flags.
    const bool explicit_mode = (ch_flags & (SC_NET_CH_RELIABLE | SC_NET_CH_UNRELIABLE)) != 0;
    const bool allow_rel = explicit_mode ? ((ch_flags & SC_NET_CH_RELIABLE) != 0) : true;
    const bool allow_unrel = explicit_mode ? ((ch_flags & SC_NET_CH_UNRELIABLE) != 0) : false;
    if (unreliable && !allow_unrel)
        return SC_ERR_INVALID_ARG;
    if (!unreliable && !allow_rel)
        return SC_ERR_INVALID_ARG;

    wire::mods::ModNetPacket pkt;
    pkt.mod_id_hash = mod_hash;
    pkt.channel_id = (uint16_t)channel;
    pkt.opcode = opcode;
    pkt.flags = (uint8_t)(route_flag | (unreliable ? 0u : wire::mods::NF_RELIABLE));
    pkt.target_peer = target_peer;
    pkt.sender_peer = g_ctx.sess->my_id();
    if (len > 0) {
        const auto* b = static_cast<const uint8_t*>(data);
        pkt.payload.assign(b, b + len);
    }
    if (!pkt.valid_for_send())
        return SC_ERR_INVALID_ARG;

    net::Writer w;
    pkt.write(w);
    if (is_host) {
        if (route_flag == wire::mods::NF_BROADCAST) {
            if (unreliable) {
                for (const auto& p : g_ctx.sess->players())
                    if (p.id != 0)
                        g_ctx.sess->send_unreliable_to(p.id, net::MSG_MOD_NET, w);
            } else {
                g_ctx.sess->broadcast_reliable(net::MSG_MOD_NET, w);
            }
        } else if (route_flag == wire::mods::NF_TO_PEER) {
            if (target_peer == 0)
                return SC_ERR_INVALID_ARG;
            bool ok = unreliable ? g_ctx.sess->send_unreliable_to(target_peer, net::MSG_MOD_NET, w)
                                 : g_ctx.sess->send_reliable_to(target_peer, net::MSG_MOD_NET, w);
            if (!ok)
                return SC_ERR_NOT_FOUND;
        } else {
            return SC_OK; // Host sending to host is a no-op
        }
    } else {
        bool ok = unreliable ? g_ctx.sess->send_unreliable_to(0, net::MSG_MOD_NET, w)
                             : g_ctx.sess->send_reliable_to(0, net::MSG_MOD_NET, w);
        if (!ok)
            return SC_ERR_NOT_IN_SESSION;
    }
    return SC_OK;
}

int32_t SC_CDECL api_net_send_to_peer(ScModHandle self, ScChannelId channel, uint32_t peer_id, uint16_t opcode,
                                      const void* data, uint32_t len, uint32_t send_flags)
{
    if (peer_id >= SC_MAX_PLAYERS)
        return SC_ERR_INVALID_ARG;
    return send_mod_net_impl(self, channel, wire::mods::NF_TO_PEER, (uint8_t)peer_id, opcode, data, len, send_flags);
}

int32_t SC_CDECL api_net_send_to_host(ScModHandle self, ScChannelId channel, uint16_t opcode, const void* data,
                                      uint32_t len, uint32_t send_flags)
{
    return send_mod_net_impl(self, channel, wire::mods::NF_TO_HOST, 0u, opcode, data, len, send_flags);
}

int32_t SC_CDECL api_net_broadcast(ScModHandle self, ScChannelId channel, uint16_t opcode, const void* data,
                                   uint32_t len, uint32_t send_flags)
{
    return send_mod_net_impl(self, channel, wire::mods::NF_BROADCAST, 0u, opcode, data, len, send_flags);
}

int32_t SC_CDECL api_sync_kv_set(ScModHandle self, const char* key, const void* data, uint32_t len)
{
    if (!key || !*key || strlen(key) + 3u > wire::mods::kMaxSyncKeyLen)
        return SC_ERR_INVALID_ARG;
    if (len > wire::mods::kMaxSyncValueLen || (len > 0 && !data))
        return len > wire::mods::kMaxSyncValueLen ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() != net::Role::Host)
        return SC_ERR_PERMISSION;

    uint32_t mod_hash = 0;
    uint32_t seq = 0;
    std::vector<uint8_t> bytes;
    if (len > 0) {
        const auto* b = static_cast<const uint8_t*>(data);
        bytes.assign(b, b + len);
    }
    std::vector<std::shared_ptr<CallbackBox<ScSyncKvFn>>> subs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
        auto& kv_map = g_sync_kv[mod_hash];
        if (kv_map.find(key) == kv_map.end() && kv_map.size() >= kMaxSyncKvPerMod)
            return SC_ERR_LIMIT_REACHED;
        auto& entry = kv_map[key];
        entry.data = bytes;
        entry.seq++;
        seq = entry.seq;
        for (const auto& s : g_kv_subs) {
            if (s.mod_id_hash == mod_hash && s.cb && s.cb->fn &&
                (s.prefix.empty() || std::string_view(key).rfind(s.prefix, 0) == 0))
                subs.push_back(s.cb);
        }
    }
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_OPTION;
        msg.mod_id_hash = mod_hash;
        msg.key = std::string("kv:") + key;
        msg.value = bytes;
        msg.seq = seq;
        if (msg.valid_for_send()) {
            net::Writer w;
            msg.write(w);
            g_ctx.sess->broadcast_reliable(net::MSG_MOD_SYNC, w);
        }
    }
    for (const auto& cb : subs) {
        if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
            cb->fn(cb->user, key, bytes.empty() ? nullptr : bytes.data(), (uint32_t)bytes.size(), seq);
    }
    return SC_OK;
}

int32_t SC_CDECL api_sync_kv_get(ScModHandle self, const char* key, void* out_buf, uint32_t buf_cap, uint32_t* out_len)
{
    if (!key || !*key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    auto mit = g_sync_kv.find(mod->id_hash);
    if (mit == g_sync_kv.end())
        return SC_ERR_NOT_FOUND;
    auto kit = mit->second.find(key);
    if (kit == mit->second.end())
        return SC_ERR_NOT_FOUND;
    const auto& v = kit->second.data;
    if (out_len)
        *out_len = (uint32_t)v.size();
    if (v.size() > buf_cap)
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!v.empty() && out_buf)
        memcpy(out_buf, v.data(), v.size());
    return SC_OK;
}

int32_t SC_CDECL api_sync_kv_subscribe(ScModHandle self, const char* key_prefix, ScSyncKvFn fn, void* user,
                                       ScDestroyFn destroy, ScSubHandle* out_sub)
{
    if (!fn || !out_sub)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    SyncKvSub s;
    s.handle = g_next_sub_handle++;
    s.owner = self;
    s.mod_id_hash = mod->id_hash;
    s.prefix = key_prefix ? key_prefix : "";
    s.cb = std::make_shared<CallbackBox<ScSyncKvFn>>(fn, user, destroy);
    *out_sub = s.handle;
    g_kv_subs.push_back(std::move(s));
    return SC_OK;
}

int32_t SC_CDECL api_sync_kv_unsubscribe(ScSubHandle sub)
{
    std::shared_ptr<CallbackBox<ScSyncKvFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_kv_subs.begin(); it != g_kv_subs.end(); ++it) {
            if (it->handle == sub) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_kv_subs.erase(it);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

// ---- Domain 4: Entity, LiveRef, Ext-State & Limit Guards ----

int32_t SC_CDECL api_entity_from_raw(void* raw_obj, uint32_t noun_hint, ScEntityHandle* out_handle)
{
    if (!raw_obj || !out_handle)
        return SC_ERR_INVALID_ARG;
    game::LiveRef ref = game::live_ref(raw_obj, noun_hint);
    if (!ref)
        return SC_ERR_NOT_FOUND;
    out_handle->serial = ref.serial;
    out_handle->noun = ref.noun;
    out_handle->raw_hint = (uintptr_t)ref.p;
    return SC_OK;
}

void* SC_CDECL api_entity_resolve(ScEntityHandle handle)
{
    if (!handle.raw_hint || handle.serial == 0)
        return nullptr;
    game::LiveRef ref{reinterpret_cast<void*>(handle.raw_hint), handle.serial, handle.noun};
    return game::live(ref);
}

uint8_t SC_CDECL api_entity_is_live(ScEntityHandle handle)
{
    if (!handle.raw_hint || handle.serial == 0)
        return 0u;
    game::LiveRef ref{reinterpret_cast<void*>(handle.raw_hint), handle.serial, handle.noun};
    return game::alive(ref) ? 1u : 0u;
}

int32_t SC_CDECL api_entity_get_net_id(ScEntityHandle handle, uint32_t* out_net_id)
{
    if (!out_net_id)
        return SC_ERR_INVALID_ARG;
    void* obj = api_entity_resolve(handle);
    if (!obj || !g_ctx.entity_net_id)
        return SC_ERR_NOT_FOUND;
    uint32_t nid = g_ctx.entity_net_id(obj);
    if (nid == 0xFFFFFFFFu)
        return SC_ERR_NOT_FOUND;
    *out_net_id = nid;
    return SC_OK;
}

int32_t SC_CDECL api_entity_by_net_id(uint32_t net_id, ScEntityHandle* out_handle)
{
    if (!out_handle || !g_ctx.entity_by_net_id)
        return SC_ERR_INVALID_ARG;
    void* obj = g_ctx.entity_by_net_id(net_id);
    if (!obj)
        return SC_ERR_NOT_FOUND;
    return api_entity_from_raw(obj, 0u, out_handle);
}

int32_t SC_CDECL api_entity_set_ext_state(ScModHandle self, uint32_t net_id, const char* key, const void* data,
                                          uint32_t len)
{
    if (!key || !*key || strlen(key) > wire::mods::kMaxSyncKeyLen)
        return SC_ERR_INVALID_ARG;
    if (len > wire::mods::kMaxSyncValueLen || (len > 0 && !data))
        return len > wire::mods::kMaxSyncValueLen ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() != net::Role::Host)
        return SC_ERR_PERMISSION;

    uint32_t mod_hash = 0;
    std::vector<uint8_t> bytes;
    if (len > 0) {
        const auto* b = static_cast<const uint8_t*>(data);
        bytes.assign(b, b + len);
    }
    std::vector<std::shared_ptr<CallbackBox<ScExtStateFn>>> subs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
        auto& ent_map = g_entity_ext[mod_hash];
        if (ent_map.find(net_id) == ent_map.end() && ent_map.size() >= kMaxExtEntitiesPerMod)
            return SC_ERR_LIMIT_REACHED;
        auto& key_map = ent_map[net_id];
        if (key_map.find(key) == key_map.end() && key_map.size() >= kMaxExtKeysPerEntity)
            return SC_ERR_LIMIT_REACHED;
        key_map[key] = bytes;
        for (const auto& s : g_ext_subs) {
            if (s.mod_id_hash == mod_hash && s.cb && s.cb->fn &&
                (s.prefix.empty() || std::string_view(key).rfind(s.prefix, 0) == 0))
                subs.push_back(s.cb);
        }
    }
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_ENTITY_EXT;
        msg.mod_id_hash = mod_hash;
        msg.target_net_id = net_id;
        msg.key = key;
        msg.value = bytes;
        if (msg.valid_for_send()) {
            net::Writer w;
            msg.write(w);
            g_ctx.sess->broadcast_reliable(net::MSG_MOD_SYNC, w);
        }
    }
    for (const auto& cb : subs) {
        if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
            cb->fn(cb->user, net_id, key, bytes.empty() ? nullptr : bytes.data(), (uint32_t)bytes.size());
    }
    return SC_OK;
}

int32_t SC_CDECL api_entity_get_ext_state(ScModHandle self, uint32_t net_id, const char* key, void* out_buf,
                                          uint32_t buf_cap, uint32_t* out_len)
{
    if (!key || !*key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    auto mit = g_entity_ext.find(mod->id_hash);
    if (mit == g_entity_ext.end())
        return SC_ERR_NOT_FOUND;
    auto eit = mit->second.find(net_id);
    if (eit == mit->second.end())
        return SC_ERR_NOT_FOUND;
    auto kit = eit->second.find(key);
    if (kit == eit->second.end())
        return SC_ERR_NOT_FOUND;
    const auto& v = kit->second;
    if (out_len)
        *out_len = (uint32_t)v.size();
    if (v.size() > buf_cap)
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!v.empty() && out_buf)
        memcpy(out_buf, v.data(), v.size());
    return SC_OK;
}

int32_t SC_CDECL api_entity_subscribe_ext_state(ScModHandle self, const char* key_prefix, ScExtStateFn fn, void* user,
                                                ScDestroyFn destroy, ScSubHandle* out_sub)
{
    if (!fn || !out_sub)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    ExtStateSub s;
    s.handle = g_next_sub_handle++;
    s.owner = self;
    s.mod_id_hash = mod->id_hash;
    s.prefix = key_prefix ? key_prefix : "";
    s.cb = std::make_shared<CallbackBox<ScExtStateFn>>(fn, user, destroy);
    *out_sub = s.handle;
    g_ext_subs.push_back(std::move(s));
    return SC_OK;
}

int32_t SC_CDECL api_entity_unsubscribe_ext_state(ScSubHandle sub)
{
    std::shared_ptr<CallbackBox<ScExtStateFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_ext_subs.begin(); it != g_ext_subs.end(); ++it) {
            if (it->handle == sub) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_ext_subs.erase(it);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

int32_t SC_CDECL api_limit_guard_request(ScModHandle self, ScLimitKind kind, uint32_t requested_cap,
                                         uint32_t* out_effective_cap)
{
    if (self == SC_MOD_HANDLE_INVALID || (uint32_t)kind >= (uint32_t)SC_LIMIT_COUNT)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    uint32_t eff = modsdk_hooks::limit_request(self, kind, requested_cap);
    if (out_effective_cap)
        *out_effective_cap = eff;
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host)
        broadcast_limit_sync(kind, eff);
    return SC_OK;
}

// ---- Domain 5: Typed Stage & Subsystem Hook Registration ----

ScHookHandle SC_CDECL api_hook_add(ScModHandle self, ScHookId hook_id, int32_t priority, ScHookFn fn, void* user,
                                   ScDestroyFn destroy)
{
    if (self == SC_MOD_HANDLE_INVALID)
        return SC_HOOK_HANDLE_INVALID;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_HOOK_HANDLE_INVALID;
    }
    return modsdk_hooks::add(self, hook_id, priority, fn, user, destroy);
}

uint8_t SC_CDECL api_hook_remove(ScHookHandle handle)
{
    return modsdk_hooks::remove(handle) ? 1u : 0u;
}

// ---- Domain 6: Persistence & Autosave ----

int32_t SC_CDECL api_store_put_world(ScModHandle self, const char* key, const void* data, uint32_t len)
{
    if (!key || !*key || strlen(key) > 128u)
        return SC_ERR_INVALID_ARG;
    if (len > SC_STORE_MAX_MOD_BYTES || (len > 0 && !data))
        return len > SC_STORE_MAX_MOD_BYTES ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;

    std::vector<uint8_t> bytes;
    if (len > 0) {
        const auto* b = static_cast<const uint8_t*>(data);
        bytes.assign(b, b + len);
    }
    uint32_t mod_hash = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        hydrate_store_from_disk_locked();
        mod_hash = mod->id_hash;
        auto& map = g_world_store_cache[mod->manifest.id];
        auto prev = map.find(key);
        std::vector<uint8_t> old_val;
        bool had_old = (prev != map.end());
        if (had_old)
            old_val = prev->second;
        map[key] = bytes;

        std::vector<uint8_t> blob;
        if (!encode_kv_blob(map, blob)) {
            if (had_old)
                map[key] = std::move(old_val);
            else
                map.erase(key);
            return SC_ERR_TOO_LARGE;
        }
        if (pstore::Store* st = store::world()) {
            std::string feat = store_feature_name(mod->manifest.id);
            if (!feat.empty())
                st->put_world(feat, 1, std::move(blob));
        }
    }
    if (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_WORLD_STORE;
        msg.mod_id_hash = mod_hash;
        msg.key = key;
        msg.value = bytes;
        if (msg.valid_for_send()) {
            net::Writer w;
            msg.write(w);
            g_ctx.sess->broadcast_reliable(net::MSG_MOD_SYNC, w);
        }
    }
    return SC_OK;
}

int32_t SC_CDECL api_store_get_world(ScModHandle self, const char* key, void* out_buf, uint32_t buf_cap,
                                     uint32_t* out_len)
{
    if (!key || !*key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    hydrate_store_from_disk_locked();
    auto mit = g_world_store_cache.find(mod->manifest.id);
    if (mit == g_world_store_cache.end())
        return SC_ERR_NOT_FOUND;
    auto kit = mit->second.find(key);
    if (kit == mit->second.end())
        return SC_ERR_NOT_FOUND;
    const auto& v = kit->second;
    if (out_len)
        *out_len = (uint32_t)v.size();
    if (v.size() > buf_cap)
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!v.empty() && out_buf)
        memcpy(out_buf, v.data(), v.size());
    return SC_OK;
}

int32_t SC_CDECL api_store_put_player(ScModHandle self, const char* player_key, const char* key, const void* data,
                                      uint32_t len)
{
    if (!player_key || !*player_key || !key || !*key || strlen(key) > 128u)
        return SC_ERR_INVALID_ARG;
    if (len > SC_STORE_MAX_MOD_BYTES || (len > 0 && !data))
        return len > SC_STORE_MAX_MOD_BYTES ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;

    std::vector<uint8_t> bytes;
    if (len > 0) {
        const auto* b = static_cast<const uint8_t*>(data);
        bytes.assign(b, b + len);
    }
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    hydrate_store_from_disk_locked();
    auto& map = g_player_store_cache[mod->manifest.id][player_key];
    auto prev = map.find(key);
    std::vector<uint8_t> old_val;
    bool had_old = (prev != map.end());
    if (had_old)
        old_val = prev->second;
    map[key] = bytes;

    std::vector<uint8_t> blob;
    if (!encode_kv_blob(map, blob)) {
        if (had_old)
            map[key] = std::move(old_val);
        else
            map.erase(key);
        return SC_ERR_TOO_LARGE;
    }
    if (pstore::Store* st = store::world()) {
        std::string feat = store_feature_name(mod->manifest.id);
        if (!feat.empty())
            st->put(player_key, st->name_of(player_key), feat, 1, std::move(blob), store::now_unix());
    }
    return SC_OK;
}

int32_t SC_CDECL api_store_get_player(ScModHandle self, const char* player_key, const char* key, void* out_buf,
                                      uint32_t buf_cap, uint32_t* out_len)
{
    if (!player_key || !*player_key || !key || !*key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    hydrate_store_from_disk_locked();
    auto mit = g_player_store_cache.find(mod->manifest.id);
    if (mit == g_player_store_cache.end())
        return SC_ERR_NOT_FOUND;
    auto pit = mit->second.find(player_key);
    if (pit == mit->second.end())
        return SC_ERR_NOT_FOUND;
    auto kit = pit->second.find(key);
    if (kit == pit->second.end())
        return SC_ERR_NOT_FOUND;
    const auto& v = kit->second;
    if (out_len)
        *out_len = (uint32_t)v.size();
    if (v.size() > buf_cap)
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!v.empty() && out_buf)
        memcpy(out_buf, v.data(), v.size());
    return SC_OK;
}

std::wstring mod_config_ini_path(ScModHandle self, bool create_dir, std::wstring& out_dir)
{
    out_dir.clear();
    std::string id;
    std::wstring dir_w;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (ModRecord* m = find_mod_by_handle_locked(self)) {
            id = m->manifest.id;
            dir_w = m->dir_w;
        }
    }
    if (id.empty())
        return {};
    if (dir_w.empty()) {
        std::wstring root = g_H && g_H->mods_dir ? widen_utf8(g_H->mods_dir()) : std::wstring();
        if (root.empty())
            return {};
        std::wstring cm = root + L"\\coop_mods";
        if (create_dir)
            CreateDirectoryW(cm.c_str(), nullptr);
        dir_w = cm + L"\\" + widen_utf8(id);
    }
    if (create_dir)
        CreateDirectoryW(dir_w.c_str(), nullptr);
    out_dir = dir_w;
    return dir_w + L"\\config.ini";
}

bool normalize_ini_section_and_key(const char* section, const char* key, std::wstring& out_sec, std::wstring& out_key)
{
    if (!key || !*key || !is_valid_ini_token(key))
        return false;
    std::string_view sec_sv = (section && *section) ? std::string_view(section) : std::string_view("general");
    if (!is_valid_ini_token(sec_sv))
        return false;
    out_sec = widen_utf8(sec_sv);
    out_key = widen_utf8(key);
    return !out_sec.empty() && !out_key.empty();
}

std::wstring sanitize_ini_value(const char* val)
{
    if (!val)
        return {};
    std::string clean;
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(val); *p && clean.size() < 511u; ++p) {
        if (*p == '\r' || *p == '\n')
            continue;
        clean.push_back((char)*p);
    }
    return widen_utf8(clean);
}

int32_t SC_CDECL api_config_get_int(ScModHandle self, const char* section, const char* key, int32_t def_val)
{
    std::wstring sec_w, key_w, dir_w;
    if (!normalize_ini_section_and_key(section, key, sec_w, key_w))
        return def_val;
    std::wstring ini = mod_config_ini_path(self, false, dir_w);
    if (ini.empty())
        return def_val;
    return (int32_t)GetPrivateProfileIntW(sec_w.c_str(), key_w.c_str(), (INT)def_val, ini.c_str());
}

int32_t SC_CDECL api_config_set_int(ScModHandle self, const char* section, const char* key, int32_t val)
{
    std::wstring sec_w, key_w, dir_w;
    if (!normalize_ini_section_and_key(section, key, sec_w, key_w))
        return SC_ERR_INVALID_ARG;
    std::wstring ini = mod_config_ini_path(self, true, dir_w);
    if (ini.empty())
        return SC_ERR_NOT_FOUND;
    wchar_t buf[32];
    swprintf(buf, 32, L"%d", (int)val);
    return WritePrivateProfileStringW(sec_w.c_str(), key_w.c_str(), buf, ini.c_str()) ? SC_OK : SC_ERR_INTERNAL;
}

int32_t SC_CDECL api_config_get_str(ScModHandle self, const char* section, const char* key, const char* def_val,
                                    char* out_buf, uint32_t buf_cap)
{
    std::wstring sec_w, key_w, dir_w;
    if (!normalize_ini_section_and_key(section, key, sec_w, key_w))
        return SC_ERR_INVALID_ARG;
    const char* def = def_val ? def_val : "";
    std::wstring ini = mod_config_ini_path(self, false, dir_w);
    if (ini.empty())
        return SC_ERR_NOT_FOUND;
    std::wstring def_w = widen_utf8(def);
    wchar_t tmp[512] = {};
    GetPrivateProfileStringW(sec_w.c_str(), key_w.c_str(), def_w.c_str(), tmp, (DWORD)std::size(tmp), ini.c_str());
    std::string utf8_val = narrow_utf8(tmp);
    if (out_buf && buf_cap > 0)
        copy_str_trunc(out_buf, buf_cap, utf8_val);
    return (int32_t)utf8_val.size();
}

int32_t SC_CDECL api_config_set_str(ScModHandle self, const char* section, const char* key, const char* val)
{
    std::wstring sec_w, key_w, dir_w;
    if (!normalize_ini_section_and_key(section, key, sec_w, key_w))
        return SC_ERR_INVALID_ARG;
    std::wstring ini = mod_config_ini_path(self, true, dir_w);
    if (ini.empty())
        return SC_ERR_NOT_FOUND;
    std::wstring val_w = sanitize_ini_value(val);
    return WritePrivateProfileStringW(sec_w.c_str(), key_w.c_str(), val_w.c_str(), ini.c_str()) ? SC_OK
                                                                                                 : SC_ERR_INTERNAL;
}

int32_t SC_CDECL api_autosave_inhibit(ScModHandle self, uint8_t inhibit, const char* reason)
{
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    mod->inhibit_autosave = inhibit != 0;
    mod->inhibit_reason = (inhibit && reason && *reason) ? reason : (inhibit ? ("mod " + mod->manifest.id) : "");
    return SC_OK;
}

// ---- Domain 7: DBPF, PropertyList & Asset Helpers ----

int32_t SC_CDECL api_dbpf_gameplay_hash(uint64_t* out_gameplay_hash, uint64_t* out_asset_hash)
{
    std::vector<std::pair<uint64_t, uint64_t>> pkg_hashes;
    std::vector<PropAuditEntry> audits;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        pkg_hashes.reserve(g_packages.size());
        for (const auto& p : g_packages) {
            if (p.info.is_stock || !p.info.enabled)
                continue;
            pkg_hashes.emplace_back(p.info.gameplay_hash64, p.info.asset_hash64);
        }
        audits = collect_upe_audits_locked();
    }
    uint64_t gp = 0ull;
    uint64_t as = 0ull;
    combine_package_and_upe_hashes(pkg_hashes, audits, gp, as);
    if (out_gameplay_hash)
        *out_gameplay_hash = gp;
    if (out_asset_hash)
        *out_asset_hash = as;
    return SC_OK;
}

uint32_t SC_CDECL api_dbpf_package_count(void)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return (uint32_t)g_packages.size();
}

int32_t SC_CDECL api_dbpf_package_info(uint32_t index, ScPackageInfo* out_info)
{
    if (!out_info || out_info->struct_size < sizeof(ScPackageInfo))
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    if (index >= g_packages.size())
        return SC_ERR_NOT_FOUND;
    uint32_t sz = std::min<uint32_t>(out_info->struct_size, (uint32_t)sizeof(*out_info));
    *out_info = g_packages[index].info;
    out_info->struct_size = sz;
    return SC_OK;
}

int32_t SC_CDECL api_part_register_fallback_hint(ScModHandle self, const ScPartFallbackHint* hint)
{
    if (self == SC_MOD_HANDLE_INVALID || !hint || hint->struct_size < sizeof(ScPartFallbackHint))
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    return modsdk_hooks::part_hint_add(self, *hint) ? SC_OK : SC_ERR_INVALID_ARG;
}

void upsert_upe_audit_locked(ScModHandle owner, uint32_t group, uint32_t instance, uint32_t prop_id,
                             std::vector<uint8_t> val_bytes)
{
    for (auto& oa : g_upe_audits) {
        if (oa.owner == owner && oa.entry.group == group && oa.entry.instance == instance &&
            oa.entry.prop_id == prop_id) {
            oa.entry.value_bytes = std::move(val_bytes);
            return;
        }
    }
    if (g_upe_audits.size() < 4096u)
        g_upe_audits.push_back({owner, {group, instance, prop_id, std::move(val_bytes)}});
}

int32_t SC_CDECL api_prop_override_audit_add(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id,
                                             uint64_t value_hash, uint8_t affects_gameplay)
{
    if (!prop_key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!find_mod_by_handle_locked(self))
        return SC_ERR_NOT_FOUND;
    if (!affects_gameplay) {
        remove_upe_audit_locked(self, prop_key->group, prop_key->instance, prop_id);
        return SC_OK;
    }
    std::vector<uint8_t> vb(8);
    memcpy(vb.data(), &value_hash, 8);
    upsert_upe_audit_locked(self, prop_key->group, prop_key->instance, prop_id, std::move(vb));
    return SC_OK;
}

int32_t SC_CDECL api_prop_get_u32(const ScResourceKey* prop_key, uint32_t prop_id, uint32_t* out_val)
{
    if (!prop_key || !out_val)
        return SC_ERR_INVALID_ARG;
    if (!a_PropGetUInt32)
        return SC_ERR_UNSUPPORTED;
    void* pl = nullptr;
    int32_t rc = open_spore_prop_list(*prop_key, pl);
    if (rc != SC_OK)
        return rc;
    bool existed_local = false;
    uint16_t orig_type = 0;
    uint16_t orig_flags = 0;
    uint32_t orig_bits = 0;
    if (probe_local_prop(pl, prop_id, existed_local, orig_type, orig_flags, orig_bits) &&
        (orig_type != kPropTypeUInt32 || (orig_flags & kPropFlagArrayOrHeapMask) != 0u)) {
        release_spore_prop_list(pl);
        return SC_ERR_INVALID_ARG; // Refuse array/heap or wrong-type properties (prevents empty-array NULL deref)
    }
    uint32_t val = 0;
    bool ok = skg::cdecl_call<bool>(a_PropGetUInt32, pl, prop_id, &val);
    release_spore_prop_list(pl);
    if (!ok)
        return SC_ERR_NOT_FOUND;
    *out_val = val;
    return SC_OK;
}

int32_t SC_CDECL api_prop_set_u32(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id, uint32_t val)
{
    if (!prop_key)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    void* pl = nullptr;
    int32_t rc = open_spore_prop_list(*prop_key, pl);
    if (rc != SC_OK)
        return rc;

    bool existed_local = false;
    uint16_t orig_type = 0;
    uint16_t orig_flags = 0;
    uint32_t orig_bits = 0;
    if (probe_local_prop(pl, prop_id, existed_local, orig_type, orig_flags, orig_bits) &&
        (orig_type != kPropTypeUInt32 || (orig_flags & kPropFlagArrayOrHeapMask) != 0u)) {
        release_spore_prop_list(pl);
        return SC_ERR_INVALID_ARG; // Refuse to overwrite non-uint32 or array/heap property (local or inherited)
    }

    SporeInlineProperty prop{};
    prop.data[0] = val;
    prop.flags = 0;
    prop.type = kPropTypeUInt32;
    skg::vcall<void>(pl, 0x14 / 4, prop_id, (const void*)&prop); // PropertyList::SetProperty
    release_spore_prop_list(pl);

    std::lock_guard<std::mutex> lk(g_mu);
    auto& saved = g_prop_saved[{*prop_key, prop_id}];
    if (saved.owners.empty()) {
        saved.existed_locally = existed_local;
        saved.orig_type = orig_type;
        saved.orig_flags = orig_flags;
        saved.orig_bits = orig_bits;
    }
    if (std::find(saved.owners.begin(), saved.owners.end(), self) == saved.owners.end())
        saved.owners.push_back(self);
    std::vector<uint8_t> vb(4);
    memcpy(vb.data(), &val, 4);
    upsert_upe_audit_locked(self, prop_key->group, prop_key->instance, prop_id, std::move(vb));
    return SC_OK;
}

int32_t SC_CDECL api_prop_get_f32(const ScResourceKey* prop_key, uint32_t prop_id, float* out_val)
{
    if (!prop_key || !out_val)
        return SC_ERR_INVALID_ARG;
    if (!a_PropGetFloat)
        return SC_ERR_UNSUPPORTED;
    void* pl = nullptr;
    int32_t rc = open_spore_prop_list(*prop_key, pl);
    if (rc != SC_OK)
        return rc;
    bool existed_local = false;
    uint16_t orig_type = 0;
    uint16_t orig_flags = 0;
    uint32_t orig_bits = 0;
    if (probe_local_prop(pl, prop_id, existed_local, orig_type, orig_flags, orig_bits) &&
        (orig_type != kPropTypeFloat || (orig_flags & kPropFlagArrayOrHeapMask) != 0u)) {
        release_spore_prop_list(pl);
        return SC_ERR_INVALID_ARG; // Refuse array/heap or wrong-type properties (prevents empty-array NULL deref)
    }
    float val = 0.0f;
    bool ok = skg::cdecl_call<bool>(a_PropGetFloat, pl, prop_id, &val);
    release_spore_prop_list(pl);
    if (!ok)
        return SC_ERR_NOT_FOUND;
    *out_val = val;
    return SC_OK;
}

int32_t SC_CDECL api_prop_set_f32(ScModHandle self, const ScResourceKey* prop_key, uint32_t prop_id, float val)
{
    if (!prop_key)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    void* pl = nullptr;
    int32_t rc = open_spore_prop_list(*prop_key, pl);
    if (rc != SC_OK)
        return rc;

    bool existed_local = false;
    uint16_t orig_type = 0;
    uint16_t orig_flags = 0;
    uint32_t orig_bits = 0;
    if (probe_local_prop(pl, prop_id, existed_local, orig_type, orig_flags, orig_bits) &&
        (orig_type != kPropTypeFloat || (orig_flags & kPropFlagArrayOrHeapMask) != 0u)) {
        release_spore_prop_list(pl);
        return SC_ERR_INVALID_ARG; // Refuse to overwrite non-float or array/heap property (local or inherited)
    }

    uint32_t bits = 0;
    memcpy(&bits, &val, 4);
    SporeInlineProperty prop{};
    prop.data[0] = bits;
    prop.flags = 0;
    prop.type = kPropTypeFloat;
    skg::vcall<void>(pl, 0x14 / 4, prop_id, (const void*)&prop); // PropertyList::SetProperty
    release_spore_prop_list(pl);

    std::lock_guard<std::mutex> lk(g_mu);
    auto& saved = g_prop_saved[{*prop_key, prop_id}];
    if (saved.owners.empty()) {
        saved.existed_locally = existed_local;
        saved.orig_type = orig_type;
        saved.orig_flags = orig_flags;
        saved.orig_bits = orig_bits;
    }
    if (std::find(saved.owners.begin(), saved.owners.end(), self) == saved.owners.end())
        saved.owners.push_back(self);
    std::vector<uint8_t> vb(4);
    memcpy(vb.data(), &val, 4);
    upsert_upe_audit_locked(self, prop_key->group, prop_key->instance, prop_id, std::move(vb));
    return SC_OK;
}

// ---- Domain 8: UI, HUD, Options, Overlay, Hotkeys & i18n ----

int32_t SC_CDECL api_ui_notify(ScModHandle self, uint32_t notify_kind, const char* utf8_text)
{
    if (!utf8_text || !*utf8_text)
        return SC_ERR_INVALID_ARG;
    std::string text = utf8::clean_text(utf8_text, 240);
    if (text.empty())
        return SC_ERR_INVALID_ARG;
    const char* kind = "info";
    switch (notify_kind) {
    case SC_NOTIFY_SUCCESS: kind = "good"; break;
    case SC_NOTIFY_ERROR:   kind = "danger"; break;
    case SC_NOTIFY_WARN:    kind = "info"; break;
    case SC_NOTIFY_MOD:     kind = "info"; break;
    default:                kind = "info"; break;
    }
    if (g_ctx.feed_kind)
        g_ctx.feed_kind(text, kind);
    else if (g_ctx.feed)
        g_ctx.feed(text);
    (void)self;
    return SC_OK;
}

int32_t SC_CDECL api_ui_chat_post(ScModHandle self, const char* utf8_text, uint8_t broadcast)
{
    if (!utf8_text || !*utf8_text)
        return SC_ERR_INVALID_ARG;
    std::string text = utf8::clean_text(utf8_text, 400);
    if (text.empty())
        return SC_ERR_INVALID_ARG;
    if (broadcast && g_ctx.sess && g_ctx.sess->connected())
        g_ctx.sess->send_chat(text);
    else if (g_ctx.chat_log)
        g_ctx.chat_log(text);
    (void)self;
    return SC_OK;
}

int32_t SC_CDECL api_ui_hud_set_line(ScModHandle self, const char* slot_key, const char* utf8_text, uint32_t argb)
{
    if (!slot_key || !*slot_key)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    if (!utf8_text || !*utf8_text) {
        mod->hud_lines.erase(slot_key);
        return SC_OK;
    }
    if (mod->hud_lines.find(slot_key) == mod->hud_lines.end() && mod->hud_lines.size() >= kMaxHudLinesPerMod)
        return SC_ERR_LIMIT_REACHED;
    std::string clean = utf8::clean_text(utf8_text, 120);
    mod->hud_lines[slot_key] = {std::move(clean), argb ? argb : 0xFF8CE8B8u};
    return SC_OK;
}

int32_t SC_CDECL api_ui_register_option(ScModHandle self, const ScModOptionDef* def, ScOptionChangedFn on_change,
                                        void* user, ScDestroyFn destroy)
{
    if (!def || def->struct_size < sizeof(ScModOptionDef) || !def->key || !*def->key || !def->label || !*def->label)
        return SC_ERR_INVALID_ARG;
    if (!is_valid_option_key(def->key))
        return SC_ERR_INVALID_ARG;
    if (def->kind > (uint32_t)SC_OPT_INT_RANGE)
        return SC_ERR_INVALID_ARG;

    ModOptionDecl decl;
    decl.key = def->key;
    decl.label = def->label;
    decl.tooltip = def->tooltip ? def->tooltip : "";
    decl.kind = (ModOptionKind)def->kind;
    decl.default_val = def->default_val;
    decl.min_val = def->min_val;
    decl.max_val = def->max_val;
    decl.host_synced = def->host_synced != 0;
    if (decl.kind == ModOptionKind::Choice) {
        if (def->choice_count < 1u || !def->choice_labels)
            return SC_ERR_INVALID_ARG;
        for (uint32_t i = 0; i < def->choice_count && i < 32u; i++) {
            if (def->choice_labels[i] && *def->choice_labels[i])
                decl.choices.emplace_back(def->choice_labels[i]);
        }
        if (decl.choices.empty())
            return SC_ERR_INVALID_ARG;
    }
    decl.default_val = clamp_option_value(decl, decl.default_val);

    std::shared_ptr<CallbackBox<ScOptionChangedFn>> old_cb;
    std::shared_ptr<CallbackBox<ScOptionChangedFn>> new_cb;
    if (on_change)
        new_cb = std::make_shared<CallbackBox<ScOptionChangedFn>>(on_change, user, destroy);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod) {
            if (new_cb)
                new_cb->destroy = nullptr; // caller retains ownership on error return
            return SC_ERR_NOT_FOUND;
        }

        OptionRuntime* target = nullptr;
        for (auto& o : mod->options) {
            if (o.decl.key == decl.key) {
                target = &o;
                break;
            }
        }
        if (target) {
            if (target->cb) {
                target->cb->removed.store(true, std::memory_order_release);
                old_cb = std::move(target->cb);
            }
            int32_t prev_val = target->value;
            target->tooltip = decl.tooltip;
            target->decl = std::move(decl);
            target->value = clamp_option_value(target->decl, prev_val);
            target->cb = std::move(new_cb);
        } else {
            OptionRuntime rt;
            rt.tooltip = decl.tooltip;
            rt.decl = std::move(decl);
            std::string sec = "mod." + mod->manifest.id;
            std::string k = "opt." + rt.decl.key;
            int32_t v = g_H && g_M ? g_H->config_int(g_M, sec.c_str(), k.c_str(), rt.decl.default_val)
                                   : rt.decl.default_val;
            rt.value = clamp_option_value(rt.decl, v);
            rt.cb = std::move(new_cb);
            mod->options.push_back(std::move(rt));
        }
        mod->flags |= SC_MOD_FLAG_HAS_OPTIONS;
    }
    if (!on_change && destroy)
        destroy(user); // P2-8: never leak destroy when on_change == nullptr
    return SC_OK;
}

int32_t SC_CDECL api_ui_get_option_int(ScModHandle self, const char* key, int32_t* out_val)
{
    if (!key || !*key || !out_val)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    for (const auto& o : mod->options) {
        if (o.decl.key == key) {
            *out_val = o.value;
            return SC_OK;
        }
    }
    return SC_ERR_NOT_FOUND;
}

int32_t SC_CDECL api_ui_set_option_int(ScModHandle self, const char* key, int32_t val)
{
    if (!key || !*key)
        return SC_ERR_INVALID_ARG;
    std::string id;
    bool has_key = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        id = mod->manifest.id;
        for (const auto& o : mod->options) {
            if (o.decl.key == key) {
                has_key = true;
                break;
            }
        }
    }
    if (!has_key)
        return SC_ERR_NOT_FOUND;
    std::string err;
    return ui_set_option(id, key, val, err) ? SC_OK : SC_ERR_PERMISSION;
}

int32_t SC_CDECL api_ui_overlay_text(ScModHandle self, int32_t x, int32_t y, uint32_t argb, const char* utf8_text)
{
    if (!g_in_overlay.load(std::memory_order_acquire) || !g_H || !g_H->overlay_text)
        return SC_ERR_PERMISSION;
    if (!utf8_text || !*utf8_text)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        if (mod->overlay_text_used >= kMaxOverlayTextPerMod)
            return SC_ERR_RATE_LIMITED;
        mod->overlay_text_used++;
    }
    g_H->overlay_text(x, y, argb, utf8_text);
    return SC_OK;
}

int32_t SC_CDECL api_ui_overlay_tris(ScModHandle self, const float* xy, uint32_t tri_count, uint32_t argb)
{
    if (!g_in_overlay.load(std::memory_order_acquire) || !g_H || !sk_host_has(g_H, overlay_tris))
        return SC_ERR_PERMISSION;
    if (!xy || tri_count == 0 || tri_count > 256u)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        if (mod->overlay_tris_used + tri_count > kMaxOverlayTrisPerMod)
            return SC_ERR_RATE_LIMITED;
        mod->overlay_tris_used += tri_count;
    }
    g_H->overlay_tris(xy, (int)tri_count, argb);
    return SC_OK;
}

uint8_t SC_CDECL api_ui_world_to_screen(const ScVec3* world_pos, float out_xy[2])
{
    if (!world_pos || !out_xy || !g_H || !g_H->world_to_screen)
        return 0u;
    float w[3] = {world_pos->x, world_pos->y, world_pos->z};
    return g_H->world_to_screen(w, out_xy) != 0 ? 1u : 0u;
}

int32_t SC_CDECL api_input_register_hotkey(ScModHandle self, const char* action_id, uint32_t vk_code, uint32_t mod_mask,
                                           ScHotkeyFn fn, void* user, ScDestroyFn destroy, ScHotkeyHandle* out_handle)
{
    if (!action_id || !*action_id || vk_code == 0 || vk_code > 0xFEu || !fn || !out_handle)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    if (!find_mod_by_handle_locked(self))
        return SC_ERR_NOT_FOUND;
    if (g_hotkeys.size() >= 128u)
        return SC_ERR_LIMIT_REACHED;
    HotkeyRuntime hk;
    hk.handle = g_next_hotkey_handle++;
    hk.owner = self;
    hk.action_id = action_id;
    hk.vk_code = vk_code;
    hk.mod_mask = mod_mask;
    hk.cb = std::make_shared<CallbackBox<ScHotkeyFn>>(fn, user, destroy);
    *out_handle = hk.handle;
    g_hotkeys.push_back(std::move(hk));
    g_hotkey_count.store((uint32_t)g_hotkeys.size(), std::memory_order_release);
    return SC_OK;
}

int32_t SC_CDECL api_input_unregister_hotkey(ScHotkeyHandle handle)
{
    std::shared_ptr<CallbackBox<ScHotkeyFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_hotkeys.begin(); it != g_hotkeys.end(); ++it) {
            if (it->handle == handle) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_hotkeys.erase(it);
                g_hotkey_count.store((uint32_t)g_hotkeys.size(), std::memory_order_release);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

const char* SC_CDECL api_i18n_get_lang(void)
{
    return i18n::lang_code(i18n::lang());
}

int32_t SC_CDECL api_i18n_register_string(ScModHandle self, const char* lang_code, const char* key,
                                          const char* utf8_value)
{
    if (!lang_code || !*lang_code || !key || !*key || !utf8_value)
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_ERR_NOT_FOUND;
    mod->i18n_strings[to_lower_ascii(lang_code)][key] = utf8_value;
    return SC_OK;
}

const char* SC_CDECL api_i18n_tr(ScModHandle self, const char* key, const char* fallback_en)
{
    // P0-3: Copy resolved translation into a thread_local ring of 8 strings so subsequent i18n map
    // mutations, mod unloads, or multi-argument calls like fn(tr(a), tr(b)) never dangle or alias.
    thread_local std::string tls_ring[8];
    thread_local uint32_t tls_idx = 0u;
    const char* fb = fallback_en ? fallback_en : (key ? key : "");
    if (!key || !*key)
        return fb;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return fb;
    const char* cur = i18n::lang_code(i18n::lang());
    if (auto lit = mod->i18n_strings.find(cur); lit != mod->i18n_strings.end()) {
        if (auto kit = lit->second.find(key); kit != lit->second.end()) {
            std::string& slot = tls_ring[(tls_idx++) & 7u];
            slot = kit->second;
            return slot.c_str();
        }
    }
    if (auto enit = mod->i18n_strings.find("en"); enit != mod->i18n_strings.end()) {
        if (auto kit = enit->second.find(key); kit != enit->second.end()) {
            std::string& slot = tls_ring[(tls_idx++) & 7u];
            slot = kit->second;
            return slot.c_str();
        }
    }
    return fb;
}

// ---- Domain 9: Threading, Engine Interop & Diagnostics ----

int32_t SC_CDECL api_run_outside_frame(ScModHandle self, ScTaskFn fn, ScDestroyFn destroy, void* user)
{
    if (self == SC_MOD_HANDLE_INVALID)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    if (!g_H || !sk_can_run_outside_frame(g_H))
        return SC_ERR_UNSUPPORTED;
    if (!fn && !destroy)
        return SC_OK;
    auto* box = new ModTaskBox{self, fn, destroy, user, false, false, false};
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        g_pending_tasks.push_back(box);
    }
    if (!sk_run_outside_frame_owned(g_H, &mod_task_run, &mod_task_destroy, box)) {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        auto it = std::find(g_pending_tasks.begin(), g_pending_tasks.end(), box);
        if (it != g_pending_tasks.end())
            g_pending_tasks.erase(it);
        delete box;
        return SC_ERR_UNSUPPORTED;
    }
    return SC_OK;
}

int32_t SC_CDECL api_run_on_main(ScModHandle self, ScTaskFn fn, ScDestroyFn destroy, void* user)
{
    if (self == SC_MOD_HANDLE_INVALID)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    if (!g_H || !g_H->run_on_main)
        return SC_ERR_UNSUPPORTED;
    if (!fn && !destroy)
        return SC_OK;
    auto* box = new ModTaskBox{self, fn, destroy, user, false, false, false};
    {
        std::lock_guard<std::mutex> lk(g_tasks_mu);
        g_pending_tasks.push_back(box);
    }
    g_H->run_on_main(&mod_task_run_and_destroy, box);
    return SC_OK;
}

uint8_t SC_CDECL api_inside_frame(void)
{
    return sk_inside_frame(g_H) ? 1u : 0u;
}

uintptr_t SC_CDECL api_sym_lookup(const char* sym_name)
{
    return (g_H && g_H->sym && sym_name) ? g_H->sym(sym_name) : 0u;
}

uintptr_t SC_CDECL api_rebase(uintptr_t va_from_400000)
{
    return (g_H && g_H->rebase) ? g_H->rebase(va_from_400000) : 0u;
}

void SC_CDECL api_log(ScModHandle self, uint32_t level, const char* fmt, ...)
{
    if (!g_H || !g_M || !fmt)
        return;
    char msg[1024];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof msg, fmt, ap);
    va_end(ap);
    std::string id = "mod";
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (ModRecord* m = find_mod_by_handle_locked(self))
            id = m->manifest.id;
    }
    int sk_lvl = SK_INFO;
    if (level == SC_LOG_DEBUG)
        sk_lvl = SK_DEBUG;
    else if (level == SC_LOG_WARN)
        sk_lvl = SK_WARN;
    else if (level >= SC_LOG_ERROR)
        sk_lvl = SK_ERROR;
    g_H->log(g_M, sk_lvl, "[mod:%s] %s", id.c_str(), msg);
}

int32_t SC_CDECL api_diag_set_context(ScModHandle self, ScDiagContextFn fn, void* user, ScDestroyFn destroy)
{
    std::shared_ptr<CallbackBox<ScDiagContextFn>> old_cb;
    std::shared_ptr<CallbackBox<ScDiagContextFn>> new_cb;
    if (fn)
        new_cb = std::make_shared<CallbackBox<ScDiagContextFn>>(fn, user, destroy);
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (ModRecord* mod = find_mod_by_handle_locked(self)) {
            if (mod->diag_cb) {
                mod->diag_cb->removed.store(true, std::memory_order_release);
                old_cb = std::move(mod->diag_cb);
            }
            mod->diag_cb = std::move(new_cb);
            found = true;
        }
    }
    if (!found) {
        if (new_cb)
            new_cb->destroy = nullptr; // caller retains ownership on error return
        return SC_ERR_NOT_FOUND;
    }
    if (!fn && destroy)
        destroy(user); // P2-8: never leak destroy when clearing diag context with fn == nullptr
    return SC_OK;
}

int32_t SC_CDECL api_get_memory_status(ScMemoryStatus* out_status)
{
    if (!out_status || out_status->struct_size < sizeof(ScMemoryStatus))
        return SC_ERR_INVALID_ARG;
    std::lock_guard<std::mutex> lk(g_mu);
    uint32_t sz = std::min<uint32_t>(out_status->struct_size, (uint32_t)sizeof(*out_status));
    *out_status = g_mem_status;
    out_status->struct_size = sz;
    return SC_OK;
}

uint32_t SC_CDECL api_get_hook_collision_count(void)
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_hook_collisions;
}

double SC_CDECL api_time_seconds(void)
{
    return g_H ? g_H->time_seconds() : 0.0;
}

uint64_t SC_CDECL api_frame_index(void)
{
    return g_H ? g_H->frame_index() : 0ull;
}

const char* SC_CDECL api_get_coop_version(void)
{
    return COOP_VERSION;
}

const ScModApi g_api = {
    SC_MOD_ABI_VERSION,
    (uint32_t)sizeof(ScModApi),
    // Domain 1
    api_register_mod,
    api_unregister_mod,
    api_get_mod_count,
    api_get_mod_at,
    api_find_mod,
    api_peer_mod_status,
    // Domain 2
    api_get_session_info,
    api_get_peer_count,
    api_get_peer_info,
    api_get_local_player_key,
    api_is_host,
    api_is_solo,
    api_current_stage,
    api_is_rivals_mode,
    // Domain 3
    api_net_register_channel,
    api_net_unregister_channel,
    api_net_set_handler,
    api_net_send_to_peer,
    api_net_send_to_host,
    api_net_broadcast,
    api_sync_kv_set,
    api_sync_kv_get,
    api_sync_kv_subscribe,
    api_sync_kv_unsubscribe,
    // Domain 4
    api_entity_from_raw,
    api_entity_resolve,
    api_entity_is_live,
    api_entity_get_net_id,
    api_entity_by_net_id,
    api_entity_set_ext_state,
    api_entity_get_ext_state,
    api_entity_subscribe_ext_state,
    api_entity_unsubscribe_ext_state,
    api_limit_guard_request,
    // Domain 5
    api_hook_add,
    api_hook_remove,
    // Domain 6
    api_store_put_world,
    api_store_get_world,
    api_store_put_player,
    api_store_get_player,
    api_config_get_int,
    api_config_set_int,
    api_config_get_str,
    api_config_set_str,
    api_autosave_inhibit,
    // Domain 7
    api_dbpf_gameplay_hash,
    api_dbpf_package_count,
    api_dbpf_package_info,
    api_part_register_fallback_hint,
    api_prop_override_audit_add,
    api_prop_get_u32,
    api_prop_set_u32,
    api_prop_get_f32,
    api_prop_set_f32,
    // Domain 8
    api_ui_notify,
    api_ui_chat_post,
    api_ui_hud_set_line,
    api_ui_register_option,
    api_ui_get_option_int,
    api_ui_set_option_int,
    api_ui_overlay_text,
    api_ui_overlay_tris,
    api_ui_world_to_screen,
    api_input_register_hotkey,
    api_input_unregister_hotkey,
    api_i18n_get_lang,
    api_i18n_register_string,
    api_i18n_tr,
    // Domain 9
    api_run_outside_frame,
    api_run_on_main,
    api_inside_frame,
    api_sym_lookup,
    api_rebase,
    api_log,
    api_diag_set_context,
    api_get_memory_status,
    api_get_hook_collision_count,
    api_time_seconds,
    api_frame_index,
    api_get_coop_version,
};

// ---------------------------------------------------------------- Scanner & Managed Shadow Loader

std::wstring mods_root_w()
{
    return g_H && g_H->mods_dir ? widen_utf8(g_H->mods_dir()) : std::wstring();
}

std::wstring coop_mods_dir_w()
{
    std::wstring r = mods_root_w();
    return r.empty() ? std::wstring() : (r + L"\\coop_mods");
}

std::wstring shadow_dir_w()
{
    std::wstring r = mods_root_w();
    return r.empty() ? std::wstring() : (r + L"\\.shadow");
}

void prune_stale_sdk_shadows()
{
    std::wstring sdir = shadow_dir_w();
    if (sdir.empty())
        return;
    int inst = g_H ? g_H->instance_id() : 1;
    std::wstring pat = sdir + L"\\sdk_*.i" + std::to_wstring(inst) + L".*.dll";
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(pat.c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            DeleteFileW((sdir + L"\\" + fd.cFileName).c_str());
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void scan_packages_in_dir(const std::wstring& dir, ScPackageSource src, const std::string& path_prefix,
                          bool in_sdk_dir, const std::set<std::string>& declared_pkg_lower)
{
    if (dir.empty())
        return;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.package").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        std::string fname = narrow_utf8(fd.cFileName);
        std::string lower_fn = to_lower_ascii(fname);
        if (declared_pkg_lower.count(lower_fn))
            continue;
        std::wstring full = dir + L"\\" + fd.cFileName;
        FileClassifyResult cls = classify_file(fname, in_sdk_dir, false);
        PackageRecord pr;
        pr.full_path = full;
        pr.info.struct_size = sizeof(ScPackageInfo);
        pr.info.source = (uint32_t)(cls.is_stock ? SC_PKG_SRC_STOCK : src);
        pr.info.tier = (uint32_t)cls.suggested_tier;
        pr.info.is_stock = cls.is_stock ? 1u : 0u;
        pr.info.enabled = 1u;
        pr.info.file_size_bytes = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        copy_str_trunc(pr.info.filename, sizeof(pr.info.filename), fname);

        if (cls.is_stock) {
            std::lock_guard<std::mutex> lk(g_mu);
            g_packages.push_back(std::move(pr));
            continue;
        }

        PackageHashSummary sum{};
        uint64_t fsz = pr.info.file_size_bytes;
        uint32_t rcnt = 0;
        stream_hash_dbpf_file(full, sum, &fsz, &rcnt);
        pr.info.file_size_bytes = fsz;
        pr.info.record_count = rcnt;
        pr.info.gameplay_hash64 = sum.gameplay_hash;
        pr.info.asset_hash64 = sum.asset_hash;
        ModTier eff_tier = cls.cls == FileClassification::CustomPackage ? sum.inferred_tier : cls.suggested_tier;
        pr.info.tier = (uint32_t)eff_tier;

        std::string stem = fname;
        if (stem.size() > 8 && to_lower_ascii(stem.substr(stem.size() - 8)) == ".package")
            stem.resize(stem.size() - 8);
        std::string id = "pkg." + sanitize_id_part(stem, 30);

        std::lock_guard<std::mutex> lk(g_mu);
        const bool enabled = !in_sdk_dir || g_disabled_ids.count(id) == 0;
        pr.info.enabled = enabled ? 1u : 0u;
        g_packages.push_back(pr);
        if (find_mod_by_id_locked(id) != nullptr)
            continue;
        auto rec = std::make_unique<ModRecord>();
        rec->manifest.id = id;
        rec->manifest.name = cls.label.empty() ? fname : (cls.label + " (" + fname + ")");
        rec->manifest.version = "1.0.0";
        rec->manifest.kind = ModKind::Package;
        rec->manifest.tier = eff_tier;
        rec->manifest.description = "DBPF package (" + std::to_string(rcnt) + " records)";
        rec->id_hash = mod_id_hash(id);
        rec->is_package_entry = true;
        rec->is_managed_pkg = in_sdk_dir;
        rec->enabled = enabled;
        if (in_sdk_dir) {
            rec->pkg_files_w.push_back(full);
            rec->loaded = g_mounted_mod_dbs.count(to_lower_w(full)) > 0;
            rec->restart_needed = (!rec->enabled && rec->loaded);
        } else {
            // Packages in Data/, DataEP1/, and AppData\Spore are already mounted by Spore natively.
            rec->loaded = true;
        }
        rec->toggleable = in_sdk_dir;
        rec->path_hint = path_prefix + fname;
        rec->content_hash64 = sum.gameplay_hash ? sum.gameplay_hash : (sum.asset_hash ? sum.asset_hash : sum.cosmetic_hash);
        rec->asset_hash64 = sum.asset_hash;
        g_mods.push_back(std::move(rec));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

void add_external_entry_locked(const std::string& id, const std::string& name, const std::string& version,
                               const std::string& desc, const std::string& path_hint, bool is_hazard,
                               const std::string& hazard_reason)
{
    if (find_mod_by_id_locked(id) != nullptr)
        return;
    auto rec = std::make_unique<ModRecord>();
    rec->manifest.id = id;
    rec->manifest.name = name;
    rec->manifest.version = version.empty() ? "external" : version;
    rec->manifest.description = desc;
    rec->manifest.kind = ModKind::ExternalLoader;
    rec->manifest.tier = ModTier::ClientOnly;
    rec->id_hash = mod_id_hash(id);
    rec->is_external_info = true;
    rec->is_hazard = is_hazard;
    rec->enabled = true;
    rec->loaded = !is_hazard;
    rec->toggleable = false;
    rec->has_conflict = is_hazard;
    rec->conflict_reason = hazard_reason;
    rec->path_hint = path_hint;
    if (is_hazard)
        g_hook_collisions++;
    g_mods.push_back(std::move(rec));
}

void scan_external_loaders_and_hazards(const std::wstring& bin_dir, const std::wstring& cm_dir)
{
    // 1. Inspect loaded process modules for Ribosome, SporeModAPI, SporeModLoader, RTSSHooks.
    using Enum_t = BOOL(WINAPI*)(HANDLE, HMODULE*, DWORD, LPDWORD);
    HMODULE k32 = GetModuleHandleW(L"kernel32.dll");
    auto enum_fn = k32 ? reinterpret_cast<Enum_t>(reinterpret_cast<void*>(GetProcAddress(k32, "K32EnumProcessModules")))
                       : nullptr;
    if (enum_fn) {
        HMODULE mods[512];
        DWORD need = 0;
        if (enum_fn(GetCurrentProcess(), mods, sizeof mods, &need)) {
            DWORD count = std::min<DWORD>(need / sizeof(HMODULE), 512);
            std::lock_guard<std::mutex> lk(g_mu);
            for (DWORD i = 0; i < count; i++) {
                wchar_t buf[MAX_PATH * 2] = {};
                DWORD n = GetModuleFileNameW(mods[i], buf, (DWORD)std::size(buf));
                if (n == 0)
                    continue;
                std::string full = narrow_utf8(std::wstring_view(buf, n));
                size_t sl = full.find_last_of("\\/");
                std::string base = sl == std::string::npos ? full : full.substr(sl + 1);
                std::string lo = to_lower_ascii(base);
                FileClassifyResult cls = classify_file(base, false, false);
                if (cls.cls == FileClassification::CrashHazard) {
                    add_external_entry_locked(
                        "hazard." + sanitize_id_part(base, 24), cls.label.empty() ? base : cls.label, "loaded",
                        "External D3D9/overlay hook known to cause startup crashes with SporeCoop.", base, true,
                        "Crash hazard: " + base + " hooks Direct3D9; add SporeApp.exe exclusion or close RivaTuner");
                } else if (lo.find("ribosome") != std::string::npos) {
                    add_external_entry_locked("ext.ribosome", "Ribosome Loader", "loaded",
                                              "Ribosome C plugin loader detected (coexisting cleanly).", base, false, "");
                } else if (lo == "sporemodapi.dll" || lo.rfind("sporemodapi-", 0) == 0 || lo == "sporemodloader.dll") {
                    add_external_entry_locked("ext." + sanitize_id_part(base, 28),
                                              cls.label.empty() ? base : cls.label, "loaded",
                                              "External Spore mod loader detected in process.", base, false, "");
                }
            }
        }
    }

    // 2. Inspect SporebinEP1 for mLibs/, SporeModAPI*.dll, SporeModLoader, dinput8.dll, ribosome.dll, ModAPI/
    if (!bin_dir.empty()) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (GetFileAttributesW((bin_dir + L"\\mLibs").c_str()) != INVALID_FILE_ATTRIBUTES) {
            add_external_entry_locked("ext.mlibs", "Spore ModAPI (mLibs)", "installed",
                                      "Spore ModAPI Launcher Kit mLibs directory detected.", "SporebinEP1\\mLibs", false,
                                      "");
        }
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((bin_dir + L"\\*.dll").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                    continue;
                std::string name = narrow_utf8(fd.cFileName);
                std::string lo = to_lower_ascii(name);
                if (lo == "dinput8.dll") {
                    add_external_entry_locked("ext.dinput8", "dinput8 Loader Wrapper", "installed",
                                              "dinput8.dll wrapper next to SporeApp.exe (ModAPI / SporeModLoader).",
                                              "SporebinEP1\\dinput8.dll", false, "");
                } else if (lo.find("sporemodapi") != std::string::npos || lo.find("sporemodloader") != std::string::npos) {
                    add_external_entry_locked("ext." + sanitize_id_part(name, 28), name, "installed",
                                              "Spore ModAPI / ModLoader DLL next to SporeApp.exe.",
                                              "SporebinEP1\\" + name, false, "");
                } else if (lo.find("ribosome") != std::string::npos) {
                    add_external_entry_locked("ext.ribosome", "Ribosome Loader", "installed",
                                              "Ribosome loader DLL next to SporeApp.exe.", "SporebinEP1\\" + name, false,
                                              "");
                }
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // 3. Scan ModInfo.xml in mods/coop_mods/* or SporebinEP1/ModAPI/* for .sporemod metadata
    auto scan_modinfo_in = [](const std::wstring& root_dir, const std::string& hint_pfx) {
        if (root_dir.empty())
            return;
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((root_dir + L"\\*").c_str(), &fd);
        if (h == INVALID_HANDLE_VALUE)
            return;
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                continue;
            std::wstring xml_path = root_dir + L"\\" + fd.cFileName + L"\\ModInfo.xml";
            std::string xml;
            if (!read_file_bytes_capped(xml_path, kMaxJsonReadBytes, xml))
                continue;
            SporeModXmlInfo xinfo;
            if (!parse_modinfo_xml(xml, xinfo))
                continue;
            ModManifest mf = modinfo_to_manifest(xinfo);
            std::lock_guard<std::mutex> lk(g_mu);
            if (find_mod_by_id_locked(mf.id) != nullptr)
                continue;
            auto rec = std::make_unique<ModRecord>();
            rec->manifest = std::move(mf);
            rec->id_hash = mod_id_hash(rec->manifest.id);
            rec->is_external_info = true;
            rec->enabled = true;
            rec->loaded = true;
            rec->toggleable = false;
            rec->path_hint = hint_pfx + narrow_utf8(fd.cFileName) + "\\ModInfo.xml";
            rec->content_hash64 = fnv1a_64_str(xml);
            g_mods.push_back(std::move(rec));
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    };
    scan_modinfo_in(cm_dir, "mods\\coop_mods\\");
    if (!bin_dir.empty())
        scan_modinfo_in(bin_dir + L"\\ModAPI", "SporebinEP1\\ModAPI\\");
}

void scan_and_load_disk_mods(bool allow_load_dlls)
{
    std::wstring cm_dir = coop_mods_dir_w();
    std::wstring bin_dir = module_dir_of(GetModuleHandleW(nullptr));
    std::wstring game_root = parent_dir(bin_dir);

    std::set<std::string> declared_pkg_lower;

    // 1. Preserve already-loaded managed DLLs and dynamic bridge mods; clear stale static package/external entries.
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_packages.clear();
        g_mods.erase(std::remove_if(g_mods.begin(), g_mods.end(), [](const std::unique_ptr<ModRecord>& r) {
            return r->is_package_entry || r->is_external_info || (r->from_disk && !r->loaded);
        }), g_mods.end());
    }

    // 2. Scan mods/coop_mods/*/mod.json (silently handles missing directory).
    if (!cm_dir.empty() && GetFileAttributesW(cm_dir.c_str()) != INVALID_FILE_ATTRIBUTES) {
        WIN32_FIND_DATAW fd{};
        HANDLE h = FindFirstFileW((cm_dir + L"\\*").c_str(), &fd);
        if (h != INVALID_HANDLE_VALUE) {
            do {
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                    continue;
                if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0)
                    continue;
                std::wstring sub_dir = cm_dir + L"\\" + fd.cFileName;
                std::wstring mj_path = sub_dir + L"\\mod.json";
                if (GetFileAttributesW(mj_path.c_str()) == INVALID_FILE_ATTRIBUTES)
                    continue;

                std::string json_text;
                if (!read_file_bytes_capped(mj_path, kMaxJsonReadBytes, json_text))
                    continue;

                ModManifest mf;
                std::string perr;
                bool ok = parse_mod_json(json_text, mf, &perr);
                std::string folder_name = narrow_utf8(fd.cFileName);
                if (!ok) {
                    std::lock_guard<std::mutex> lk(g_mu);
                    std::string err_id = "err." + sanitize_id_part(folder_name, 28);
                    if (!find_mod_by_id_locked(err_id)) {
                        auto rec = std::make_unique<ModRecord>();
                        rec->manifest.id = err_id;
                        rec->manifest.name = folder_name + " (invalid mod.json)";
                        rec->manifest.version = "0.0.0";
                        rec->manifest.kind = ModKind::SdkDll;
                        rec->id_hash = mod_id_hash(err_id);
                        rec->from_disk = true;
                        rec->enabled = false;
                        rec->loaded = false;
                        rec->toggleable = false;
                        rec->has_conflict = true;
                        rec->conflict_reason = perr.empty() ? "Invalid mod.json" : perr;
                        rec->path_hint = "mods\\coop_mods\\" + folder_name + "\\mod.json";
                        g_mods.push_back(std::move(rec));
                    }
                    continue;
                }

                uint64_t content_h = 0;
                uint64_t asset_h = 0;
                std::vector<std::wstring> pkg_paths_w;
                if (!mf.entry.empty() && is_safe_rel_path(mf.entry, ".dll")) {
                    std::wstring ep = sub_dir + L"\\" + widen_utf8(mf.entry);
                    content_h = hash_file_stream_fnv64(ep);
                }
                for (const auto& pkg_rel : mf.packages) {
                    if (!is_safe_rel_path(pkg_rel, ".package"))
                        continue;
                    std::wstring pp = sub_dir + L"\\" + widen_utf8(pkg_rel);
                    pkg_paths_w.push_back(pp);
                    size_t sl = pkg_rel.find_last_of("/\\");
                    declared_pkg_lower.insert(to_lower_ascii(sl == std::string::npos ? pkg_rel : pkg_rel.substr(sl + 1)));
                    PackageHashSummary sum{};
                    uint64_t fsz = 0;
                    uint32_t rcnt = 0;
                    if (stream_hash_dbpf_file(pp, sum, &fsz, &rcnt)) {
                        if (sum.gameplay_hash)
                            content_h = content_h ? fnv1a_64(reinterpret_cast<const uint8_t*>(&sum.gameplay_hash), 8, content_h)
                                                  : sum.gameplay_hash;
                        if (sum.asset_hash)
                            asset_h = asset_h ? fnv1a_64(reinterpret_cast<const uint8_t*>(&sum.asset_hash), 8, asset_h)
                                              : sum.asset_hash;
                        PackageRecord pr;
                        pr.full_path = pp;
                        pr.info.struct_size = sizeof(ScPackageInfo);
                        pr.info.source = SC_PKG_SRC_MANAGED;
                        pr.info.tier = (uint32_t)mf.tier;
                        pr.info.record_count = rcnt;
                        pr.info.file_size_bytes = fsz;
                        pr.info.gameplay_hash64 = sum.gameplay_hash;
                        pr.info.asset_hash64 = sum.asset_hash;
                        pr.info.is_stock = 0u;
                        copy_str_trunc(pr.info.filename, sizeof(pr.info.filename), pkg_rel);
                        std::lock_guard<std::mutex> lk(g_mu);
                        pr.info.enabled = g_disabled_ids.count(mf.id) == 0 ? 1u : 0u;
                        g_packages.push_back(std::move(pr));
                    }
                }
                if (content_h == 0)
                    content_h = fnv1a_64_str(mf.id + "@" + mf.version);

                std::lock_guard<std::mutex> lk(g_mu);
                if (ModRecord* existing = find_mod_by_id_locked(mf.id)) {
                    // Already loaded (on rescan): refresh hash/package list without reloading DLL.
                    existing->content_hash64 = content_h;
                    existing->asset_hash64 = asset_h;
                    existing->pkg_files_w = std::move(pkg_paths_w);
                    continue;
                }
                auto rec = std::make_unique<ModRecord>();
                rec->manifest = std::move(mf);
                rec->id_hash = mod_id_hash(rec->manifest.id);
                rec->dir_w = sub_dir;
                if (!rec->manifest.entry.empty() && is_safe_rel_path(rec->manifest.entry, ".dll"))
                    rec->src_dll_w = sub_dir + L"\\" + widen_utf8(rec->manifest.entry);
                rec->pkg_files_w = std::move(pkg_paths_w);
                rec->path_hint = "mods\\coop_mods\\" + folder_name;
                rec->from_disk = true;
                rec->is_managed_pkg = (rec->manifest.kind == ModKind::Package);
                rec->enabled = g_disabled_ids.count(rec->manifest.id) == 0;
                // Managed .package mods become `loaded = true` only once actually mounted into Spore DBPF.
                if (rec->manifest.kind == ModKind::Package && rec->enabled && !rec->pkg_files_w.empty()) {
                    bool all_mounted = true;
                    for (const auto& pf : rec->pkg_files_w) {
                        if (!g_mounted_mod_dbs.count(to_lower_w(pf))) {
                            all_mounted = false;
                            break;
                        }
                    }
                    rec->loaded = all_mounted;
                } else {
                    rec->loaded = false;
                }
                rec->toggleable = true;
                rec->content_hash64 = content_h;
                rec->asset_hash64 = asset_h;
                init_options_from_manifest_locked(*rec);
                g_mods.push_back(std::move(rec));
            } while (FindNextFileW(h, &fd));
            FindClose(h);
        }
    }

    // 3. Scan loose .package files in mods/coop_mods/, Data/, DataEP1/, and AppData\Roaming\Spore.
    if (!cm_dir.empty())
        scan_packages_in_dir(cm_dir, SC_PKG_SRC_MANAGED, "mods\\coop_mods\\", true, declared_pkg_lower);
    if (!game_root.empty()) {
        scan_packages_in_dir(game_root + L"\\Data", SC_PKG_SRC_DATA, "Data\\", false, declared_pkg_lower);
        scan_packages_in_dir(game_root + L"\\DataEP1", SC_PKG_SRC_DATA_EP1, "DataEP1\\", false, declared_pkg_lower);
    }
    wchar_t appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata))) {
        std::wstring sp = std::wstring(appdata) + L"\\Spore";
        scan_packages_in_dir(sp, SC_PKG_SRC_APPDATA, "AppData\\Spore\\", false, declared_pkg_lower);
        scan_packages_in_dir(sp + L"\\Data", SC_PKG_SRC_APPDATA, "AppData\\Spore\\Data\\", false, declared_pkg_lower);
    }

    // 4. Detect external loaders, ModInfo.xml, Ribosome, ModAPI, and crash hazards (RTSSHooks.dll).
    scan_external_loaders_and_hazards(bin_dir, cm_dir);

    // 5. Clear prior resolved dependency/claims conflicts (preserving real load/JSON/hazard errors)
    //    so repeated Rescans never duplicate conflict text, then resolve deterministic load order.
    std::vector<ModManifest> to_resolve;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            if (!m->is_hazard && m->manifest.id.rfind("err.", 0) != 0) {
                m->has_conflict = m->load_failed;
                m->conflict_reason = m->load_failed ? m->load_error : std::string();
            }
            if ((m->from_disk || m->is_bridge) && m->enabled)
                to_resolve.push_back(m->manifest);
        }
    }
    LoadOrderResult ord = resolve_load_order(to_resolve, COOP_VERSION);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& iss : ord.issues) {
            if (ModRecord* m = find_mod_by_id_locked(iss.mod_id)) {
                m->has_conflict = true;
                if (!m->conflict_reason.empty())
                    m->conflict_reason += "; ";
                m->conflict_reason += iss.detail;
            }
            if (iss.kind == LoadIssueKind::ClaimsConflict)
                g_hook_collisions++;
        }
    }

    // 5b. Mount enabled managed .package mods via Spore DBPF (only outside Present; defers automatically
    //     to the first tick() outside Present() if IResourceManager is not initialized yet).
    if (allow_load_dlls) {
        if (!sk_inside_frame(g_H) && get_resource_manager() != nullptr) {
            mount_pending_managed_packages();
        } else {
            bool has_unmounted = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                for (const auto& m : g_mods) {
                    if (!m->enabled || m->has_conflict || m->pkg_files_w.empty())
                        continue;
                    for (const auto& pf : m->pkg_files_w) {
                        if (!g_mounted_mod_dbs.count(to_lower_w(pf))) {
                            has_unmounted = true;
                            break;
                        }
                    }
                    if (has_unmounted)
                        break;
                }
            }
            if (has_unmounted)
                g_pending_pkg_mount.store(true, std::memory_order_release);
        }
    }

    if (!allow_load_dlls) {
        // Mid-session rescans never LoadLibraryW or mount managed packages live;
        // mark enabled-vs-loaded disk mods and loose managed .packages as restart-required.
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            if ((m->from_disk || m->is_managed_pkg) && !m->has_conflict && m->enabled != m->loaded)
                m->restart_needed = true;
        }
        return;
    }

    // 6. Shadow-copy and LoadLibraryW each enabled SDK DLL in resolved topological order.
    std::wstring sdir = shadow_dir_w();
    if (!sdir.empty())
        CreateDirectoryW(sdir.c_str(), nullptr);
    int inst = g_H ? g_H->instance_id() : 1;

    for (const auto& mid : ord.order) {
        std::wstring src_dll;
        ScModHandle handle = SC_MOD_HANDLE_INVALID;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            ModRecord* rec = find_mod_by_id_locked(mid);
            if (!rec || !rec->from_disk || !rec->enabled || rec->loaded || rec->has_conflict)
                continue;
            if (rec->manifest.kind != ModKind::SdkDll && rec->manifest.kind != ModKind::Hybrid)
                continue;
            if (rec->src_dll_w.empty() || GetFileAttributesW(rec->src_dll_w.c_str()) == INVALID_FILE_ATTRIBUTES) {
                rec->load_failed = true;
                rec->load_error = "Entry DLL not found: " + rec->manifest.entry;
                rec->has_conflict = true;
                rec->conflict_reason = rec->load_error;
                continue;
            }
            src_dll = rec->src_dll_w;
            rec->handle = g_next_mod_handle++;
            handle = rec->handle;
            modsdk_hooks::set_mod_id(handle, rec->manifest.id.c_str());
        }

        int gen = ++g_shadow_gen;
        std::wstring shadow_path = sdir + L"\\sdk_" + widen_utf8(sanitize_id_part(mid, 24)) + L".i" +
                                   std::to_wstring(inst) + L"." + std::to_wstring(gen) + L".dll";
        if (!CopyFileW(src_dll.c_str(), shadow_path.c_str(), FALSE)) {
            DWORD err = GetLastError();
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                rec->load_failed = true;
                rec->load_error = "Shadow copy failed (err " + std::to_string(err) + ")";
                rec->has_conflict = true;
                rec->conflict_reason = rec->load_error;
                rec->handle = SC_MOD_HANDLE_INVALID;
            }
            modsdk_hooks::clear_mod(handle);
            continue;
        }

        HMODULE hmod = LoadLibraryW(shadow_path.c_str());
        if (!hmod) {
            DWORD err = GetLastError();
            DeleteFileW(shadow_path.c_str());
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                rec->load_failed = true;
                rec->load_error = "LoadLibraryW failed (err " + std::to_string(err) + ")";
                rec->has_conflict = true;
                rec->conflict_reason = rec->load_error;
                rec->handle = SC_MOD_HANDLE_INVALID;
            }
            modsdk_hooks::clear_mod(handle);
            continue;
        }

        auto main_fn = reinterpret_cast<ScModMainFn>(
            reinterpret_cast<void*>(GetProcAddress(hmod, SC_MOD_MAIN_SYMBOL)));
        if (!main_fn) {
            FreeLibrary(hmod);
            DeleteFileW(shadow_path.c_str());
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                rec->load_failed = true;
                rec->load_error = "Missing export sporecoop_mod_main";
                rec->has_conflict = true;
                rec->conflict_reason = rec->load_error;
                rec->handle = SC_MOD_HANDLE_INVALID;
            }
            modsdk_hooks::clear_mod(handle);
            continue;
        }

        uintptr_t base = 0;
        uint32_t sz = 0;
        get_module_image_bounds(hmod, base, sz);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                rec->module = hmod;
                rec->shadow_dll_w = shadow_path;
                rec->img_base = base;
                rec->img_size = sz;
            }
        }

        // Call entry outside g_mu so the mod can freely register hooks, channels, and options.
        const ScModInfo* info = main_fn(&g_api, handle);
        if (!info || !SC_STRUCT_HAS(info, ScModInfo, id) || info->abi_version == 0 ||
            info->abi_version > SC_MOD_ABI_VERSION) {
            cancel_tasks_for_mod(handle);
            modsdk_hooks::clear_mod(handle);
            restore_props_for_mod(handle);
            DroppedCallbacks dropped;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                cleanup_mod_resources_locked(handle, dropped);
                if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                    rec->module = nullptr;
                    rec->shadow_dll_w.clear();
                    rec->img_base = 0;
                    rec->img_size = 0;
                    rec->load_failed = true;
                    rec->load_error = "sporecoop_mod_main failed or incompatible ABI";
                    rec->has_conflict = true;
                    rec->conflict_reason = rec->load_error;
                    rec->handle = SC_MOD_HANDLE_INVALID;
                }
            }
            // Drop callbacks before checking can_unload / FreeLibrary.
            dropped = {};
            auto can_fn = reinterpret_cast<ScModCanUnloadFn>(
                reinterpret_cast<void*>(GetProcAddress(hmod, SC_MOD_CAN_UNLOAD_SYMBOL)));
            if (!can_fn || can_fn() != 0) {
                FreeLibrary(hmod);
                DeleteFileW(shadow_path.c_str());
            }
            continue;
        }

        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_handle_locked(handle)) {
                rec->on_unload = SC_STRUCT_HAS(info, ScModInfo, on_unload) ? info->on_unload : nullptr;
                if (SC_STRUCT_HAS(info, ScModInfo, flags))
                    rec->flags |= info->flags;
                rec->loaded = true;
                rec->restart_needed = false;
                rec->load_failed = false;
                rec->load_error.clear();
                rec->load_order_index = ++g_load_seq;
                if (g_H && g_M)
                    g_H->log(g_M, SK_INFO, "modsdk: loaded SDK mod '%s' v%s (gen %d, hash %s)",
                             rec->manifest.id.c_str(), rec->manifest.version.c_str(), gen,
                             hash64_short(rec->content_hash64).c_str());
            }
        }
    }
}

// ---------------------------------------------------------------- Family 11 Networking Helpers

std::vector<wire::mods::ModManifestEntry> build_local_manifest_entries_locked()
{
    std::vector<wire::mods::ModManifestEntry> entries;
    for (const auto& m : g_mods) {
        if (m->is_external_info || !m->enabled || !m->loaded)
            continue;
        wire::mods::ModManifestEntry e;
        e.id = m->manifest.id;
        e.version = m->manifest.version;
        e.kind = (uint8_t)m->manifest.kind;
        e.tier = (uint8_t)m->manifest.tier;
        e.content_hash64 = m->content_hash64;
        e.flags = (uint8_t)(wire::mods::EF_ENABLED | wire::mods::EF_LOADED);
        for (const auto& ch : g_channels) {
            if (ch.owner == m->handle && e.channels.size() < wire::mods::kMaxChannelsPerEntry)
                e.channels.push_back({(uint16_t)ch.id, ch.name});
        }
        entries.push_back(std::move(e));
        if (entries.size() >= wire::mods::kMaxManifestEntries)
            break;
    }
    return entries;
}

void send_manifest_to_peer(uint8_t peer_id, uint8_t msg_flags, uint8_t diff_status, const std::string& status_text)
{
    if (!g_ctx.sess || !g_ctx.sess->connected())
        return;
    wire::mods::ModManifestMsg msg;
    msg.msg_flags = msg_flags;
    msg.sender_peer = g_ctx.sess->my_id();
    msg.diff_status = diff_status;
    msg.status_text = status_text;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        msg.mismatch_policy = (uint8_t)g_policy;
        msg.entries = build_local_manifest_entries_locked();
        auto audits = collect_upe_audits_locked();
        net::ModHandshakeDigest d = modsdk::build_handshake_digest(msg.entries, g_policy, audits);
        msg.mod_proto_ver = d.mod_proto_ver;
        msg.required_count = d.required_count;
        msg.optional_count = d.optional_count;
        msg.required_set_hash = d.required_set_hash;
    }
    net::Writer w;
    msg.write(w);
    g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_MANIFEST, w);
}

void broadcast_option_sync(uint32_t mod_hash, const std::string& key, int32_t val)
{
    if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() != net::Role::Host)
        return;
    wire::mods::ModSyncMsg msg;
    msg.subkind = wire::mods::SYNC_OPTION;
    msg.mod_id_hash = mod_hash;
    msg.key = key;
    msg.value.resize(4);
    memcpy(msg.value.data(), &val, 4);
    if (!msg.valid_for_send())
        return;
    net::Writer w;
    msg.write(w);
    g_ctx.sess->broadcast_reliable(net::MSG_MOD_SYNC, w);
}

void broadcast_limit_sync(ScLimitKind kind, uint32_t cap)
{
    if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() != net::Role::Host)
        return;
    wire::mods::ModSyncMsg msg;
    msg.subkind = wire::mods::SYNC_LIMIT_GUARD;
    msg.mod_id_hash = mod_id_hash("sporecoop.limits");
    msg.target_net_id = (uint32_t)kind;
    msg.key = "limit";
    msg.value.resize(4);
    memcpy(msg.value.data(), &cap, 4);
    if (!msg.valid_for_send())
        return;
    net::Writer w;
    msg.write(w);
    g_ctx.sess->broadcast_reliable(net::MSG_MOD_SYNC, w);
}

void push_host_sync_state_to_peer(uint8_t peer_id)
{
    if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() != net::Role::Host)
        return;
    std::vector<wire::mods::ModSyncMsg> batch;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& m : g_mods) {
            if (!m->loaded)
                continue;
            for (const auto& o : m->options) {
                if (!o.decl.host_synced)
                    continue;
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_OPTION;
                msg.mod_id_hash = m->id_hash;
                msg.key = o.decl.key;
                msg.value.resize(4);
                memcpy(msg.value.data(), &o.value, 4);
                batch.push_back(std::move(msg));
            }
        }
        for (const auto& [mh, kvmap] : g_sync_kv) {
            for (const auto& [k, ent] : kvmap) {
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_OPTION;
                msg.mod_id_hash = mh;
                msg.key = "kv:" + k;
                msg.value = ent.data;
                msg.seq = ent.seq;
                batch.push_back(std::move(msg));
            }
        }
        for (const auto& [mh, nmap] : g_entity_ext) {
            for (const auto& [nid, kmap] : nmap) {
                for (const auto& [k, v] : kmap) {
                    wire::mods::ModSyncMsg msg;
                    msg.subkind = wire::mods::SYNC_ENTITY_EXT;
                    msg.mod_id_hash = mh;
                    msg.target_net_id = nid;
                    msg.key = k;
                    msg.value = v;
                    batch.push_back(std::move(msg));
                }
            }
        }
        for (uint32_t k = 0; k < (uint32_t)SC_LIMIT_COUNT; k++) {
            uint32_t eff = modsdk_hooks::limit_effective((ScLimitKind)k);
            if (eff > modsdk_hooks::limit_default((ScLimitKind)k)) {
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_LIMIT_GUARD;
                msg.mod_id_hash = mod_id_hash("sporecoop.limits");
                msg.target_net_id = k;
                msg.key = "limit";
                msg.value.resize(4);
                memcpy(msg.value.data(), &eff, 4);
                batch.push_back(std::move(msg));
            }
        }
        for (const auto& [mid, kvmap] : g_world_store_cache) {
            uint32_t mh = mod_id_hash(mid);
            for (const auto& [k, v] : kvmap) {
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_WORLD_STORE;
                msg.mod_id_hash = mh;
                msg.key = k;
                msg.value = v;
                batch.push_back(std::move(msg));
            }
        }
    }
    for (const auto& m : batch) {
        if (!m.valid_for_send())
            continue;
        net::Writer w;
        m.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_SYNC, w);
    }
}

void deliver_local_mod_net(const wire::mods::ModNetPacket& pkt)
{
    // Built-in diagnostic RPC channel for `coop.mods test_rpc <msg>`
    if (pkt.mod_id_hash == mod_id_hash(kDiagRpcModId) && pkt.channel_id == kDiagRpcChannelId) {
        if (pkt.payload.size() > kDiagRpcMaxPayload) {
            static uint32_t diag_drops = 0;
            if (++diag_drops <= 5 || diag_drops % 50 == 0) {
                if (g_H && g_M)
                    g_H->log(g_M, SK_WARN, "modsdk: dropped oversized test_rpc payload (%zu B > %zu B) from peer %u",
                             pkt.payload.size(), kDiagRpcMaxPayload, pkt.sender_peer);
            }
            return;
        }
        std::string raw(pkt.payload.begin(), pkt.payload.end());
        std::string txt = utf8::clean_text(raw, kDiagRpcMaxPayload);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_diag_rpc_recv++;
            g_diag_rpc_last = txt;
        }
        if (g_H && g_M)
            g_H->log(g_M, SK_INFO, "modsdk: test_rpc recv from peer %u opcode=%u msg='%s'", pkt.sender_peer,
                     pkt.opcode, txt.c_str());
        if (pkt.opcode == 1u && g_ctx.sess && g_ctx.sess->connected()) {
            // Reply with opcode 2 (pong), capped cleanly <= kDiagRpcMaxPayload.
            wire::mods::ModNetPacket rep;
            rep.mod_id_hash = pkt.mod_id_hash;
            rep.channel_id = pkt.channel_id;
            rep.opcode = 2u;
            rep.flags = (uint8_t)(wire::mods::NF_TO_PEER | wire::mods::NF_RELIABLE);
            rep.target_peer = pkt.sender_peer;
            rep.sender_peer = g_ctx.sess->my_id();
            std::string ack = "pong:" + txt;
            if (ack.size() > kDiagRpcMaxPayload)
                ack.resize(kDiagRpcMaxPayload);
            rep.payload.assign(ack.begin(), ack.end());
            net::Writer w;
            rep.write(w);
            if (g_ctx.sess->role() == net::Role::Host)
                g_ctx.sess->send_reliable_to(pkt.sender_peer, net::MSG_MOD_NET, w);
            else
                g_ctx.sess->send_reliable_to(0, net::MSG_MOD_NET, w);
        }
        return;
    }

    std::shared_ptr<CallbackBox<ScNetRecvFn>> cb;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& ch : g_channels) {
            if (ch.mod_id_hash == pkt.mod_id_hash && ch.id == pkt.channel_id) {
                // P0-2: Enforce SC_NET_CH_HOST_ONLY_SEND locally on receivers too (prevents relayed bypass).
                if ((ch.flags & SC_NET_CH_HOST_ONLY_SEND) && pkt.sender_peer != SC_PEER_HOST)
                    return;
                cb = ch.cb;
                break;
            }
        }
    }
    if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire)) {
        uint32_t sflags = (pkt.flags & wire::mods::NF_RELIABLE) ? SC_NET_SEND_RELIABLE : SC_NET_SEND_UNRELIABLE;
        cb->fn(cb->user, pkt.sender_peer, pkt.channel_id, pkt.opcode, pkt.payload.empty() ? nullptr : pkt.payload.data(),
               (uint32_t)pkt.payload.size(), sflags);
    }
}

bool apply_sync_option_locked(uint32_t mod_id_hash, const std::string& key, int32_t raw_val, int32_t& out_clamped,
                              std::shared_ptr<CallbackBox<ScOptionChangedFn>>& out_cb)
{
    if (ModRecord* mod = find_mod_by_hash_locked(mod_id_hash)) {
        for (auto& o : mod->options) {
            if (o.decl.key == key) {
                if (!o.decl.host_synced)
                    return false; // Never let Host packets overwrite a Guest's local-only option
                o.value = clamp_option_value(o.decl, raw_val);
                out_clamped = o.value;
                out_cb = o.cb;
                return true;
            }
        }
    }
    return false;
}

// ---------------------------------------------------------------- `coop.mods` Console Command

int cmd_coop_mods(void*, int argc, const char* const* argv, SkOut* out)
{
    auto say = [&](const std::string& s) {
        if (g_H && out)
            g_H->out_printf(out, "%s\n", s.c_str());
    };
    std::string sub = argc > 1 ? to_lower_ascii(argv[1]) : "list";
    if (sub == "list") {
        auto snap = ui_snapshot();
        char hdr[256];
        snprintf(hdr, sizeof hdr, "mods: total=%zu (sdk=%d pkg=%d ext=%d issues=%d) policy=%s %s",
                 snap.entries.size(), snap.total_sdk, snap.total_packages, snap.total_external, snap.issue_count,
                 mismatch_policy_name((MismatchPolicy)snap.mismatch_policy),
                 coop_ui::mods_layout::format_mem_health(snap.mem).c_str());
        say(hdr);
        for (const auto& e : snap.entries) {
            auto badge = coop_ui::mods_layout::format_badge_text(e);
            std::string line = "  " + e.id + " v" + e.version + " [" + badge + "]";
            if (!e.hash_short.empty())
                line += " hash=" + e.hash_short;
            if (!e.conflict_reason.empty())
                line += " reason=" + e.conflict_reason;
            for (const auto& o : e.options) {
                line += " " + o.key + "=" + coop_ui::mods_layout::format_option_value(o);
            }
            say(line);
        }
        return 0;
    }
    if ((sub == "enable" || sub == "disable") && argc > 2) {
        std::string err;
        bool on = (sub == "enable");
        if (ui_toggle_mod(argv[2], on, err))
            say(std::string("mod ") + argv[2] + (on ? " enabled" : " disabled") + " (restart to apply)");
        else
            say("error: " + err);
        return 0;
    }
    if (sub == "rescan") {
        ui_rescan();
        say("mods rescanned");
        return 0;
    }
    if (sub == "policy" && argc > 2) {
        MismatchPolicy p = MismatchPolicy::Warn;
        if (!parse_mismatch_policy(argv[2], p)) {
            say("usage: coop.mods policy <warn|strict|allow>");
            return 1;
        }
        std::string err;
        if (ui_set_policy((int)p, err))
            say(std::string("policy set to ") + mismatch_policy_name(p));
        else
            say("error: " + err);
        return 0;
    }
    if (sub == "diff") {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_peer_reports.empty()) {
            say("no peer mod manifests received yet");
            return 0;
        }
        for (const auto& [pid, rep] : g_peer_reports) {
            std::string pname = g_ctx.sess ? g_ctx.sess->name_of(pid) : ("peer" + std::to_string(pid));
            say("peer " + std::to_string(pid) + " (" + pname + "): " + overall_match_status_name(rep.overall_status) +
                " allow=" + (rep.allow_join ? "1" : "0") + " - " + rep.summary);
            for (const auto& d : rep.entries) {
                say("  " + d.id + ": " + peer_mod_status_name(d.status) + " host=" + d.host_version +
                    " peer=" + d.peer_version);
            }
        }
        return 0;
    }
    if (sub == "diag") {
        say(diag_summary());
        return 0;
    }
    if (sub == "test_rpc") {
        std::string msg = "ping";
        if (argc > 2) {
            msg.clear();
            for (int i = 2; i < argc; i++) {
                if (i > 2)
                    msg += ' ';
                msg += argv[i];
            }
        }
        // Prefer example.hello_coop's "hello" channel when loaded; also support built-in sporecoop.diag RPC.
        ScModHandle hello_h = SC_MOD_HANDLE_INVALID;
        ScChannelId hello_ch = SC_CHANNEL_ID_INVALID;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* hm = find_mod_by_id_locked("example.hello_coop")) {
                if (hm->loaded) {
                    hello_h = hm->handle;
                    for (const auto& ch : g_channels) {
                        if (ch.owner == hello_h && ch.name == "hello") {
                            hello_ch = ch.id;
                            break;
                        }
                    }
                }
            }
        }
        if (hello_h != SC_MOD_HANDLE_INVALID && hello_ch != SC_CHANNEL_ID_INVALID && g_ctx.sess &&
            g_ctx.sess->connected()) {
            int32_t rc = g_ctx.sess->role() == net::Role::Host
                             ? api_net_broadcast(hello_h, hello_ch, 1u, msg.data(), (uint32_t)msg.size(),
                                                 SC_NET_SEND_RELIABLE)
                             : api_net_send_to_host(hello_h, hello_ch, 1u, msg.data(), (uint32_t)msg.size(),
                                                    SC_NET_SEND_RELIABLE);
            say("test_rpc: sent via example.hello_coop/hello rc=" + std::to_string(rc) + " msg=" + msg);
            return 0;
        }
        wire::mods::ModNetPacket pkt;
        pkt.mod_id_hash = mod_id_hash(kDiagRpcModId);
        pkt.channel_id = kDiagRpcChannelId;
        pkt.opcode = 1u;
        pkt.payload.assign(msg.begin(), msg.end());
        if (g_ctx.sess && g_ctx.sess->connected()) {
            pkt.sender_peer = g_ctx.sess->my_id();
            pkt.flags = (uint8_t)((g_ctx.sess->role() == net::Role::Host ? wire::mods::NF_BROADCAST
                                                                         : wire::mods::NF_TO_HOST) |
                                  wire::mods::NF_RELIABLE);
            net::Writer w;
            pkt.write(w);
            if (g_ctx.sess->role() == net::Role::Host)
                g_ctx.sess->broadcast_reliable(net::MSG_MOD_NET, w);
            else
                g_ctx.sess->send_reliable_to(0, net::MSG_MOD_NET, w);
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_diag_rpc_sent++;
            }
            say("test_rpc: sent via sporecoop.diag msg=" + msg);
        } else {
            pkt.sender_peer = 0;
            pkt.flags = (uint8_t)(wire::mods::NF_TO_HOST | wire::mods::NF_RELIABLE);
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_diag_rpc_sent++;
            }
            deliver_local_mod_net(pkt);
            say("test_rpc: solo loopback ok msg=" + msg);
        }
        return 0;
    }
    if (sub == "selftest") {
        auto parse_hex = [](const char* s) -> uint32_t {
            return (s && *s) ? (uint32_t)strtoul(s, nullptr, 16) : 0u;
        };
        if (argc >= 5 && to_lower_ascii(argv[2]) == "part") {
            uint32_t grp = parse_hex(argv[3]);
            uint32_t id = parse_hex(argv[4]);
            bool known = g_ctx.probe_part_known ? g_ctx.probe_part_known(id, grp) : false;
            say("selftest part: part_known=" + std::string(known ? "1" : "0"));
            return 0;
        }
        std::vector<std::string> fails;
        auto check = [&](bool cond, const std::string& what) {
            if (!cond)
                fails.push_back(what);
        };

        ScModInfo sinfo{};
        sinfo.abi_version = SC_MOD_ABI_VERSION;
        sinfo.struct_size = (uint32_t)sizeof(sinfo);
        sinfo.id = "selftest.runtime_probe";
        sinfo.name = "SelfTest Probe";
        sinfo.version = "1.0.0";
        sinfo.kind = SC_MOD_KIND_MODAPI_BRIDGE;
        sinfo.tier = SC_MOD_TIER_CLIENT_ONLY;
        ScModHandle sh = SC_MOD_HANDLE_INVALID;
        check(api_register_mod(&sinfo, nullptr, &sh) == SC_OK && sh != SC_MOD_HANDLE_INVALID,
              "register temp selftest bridge mod");

        if (argc >= 11 && to_lower_ascii(argv[2]) == "prop") {
            ScResourceKey pk{};
            pk.group = parse_hex(argv[3]);
            pk.instance = parse_hex(argv[4]);
            pk.type = tgi::kTypeProp;
            const uint32_t p_arr_u32 = parse_hex(argv[5]);
            const uint32_t p_arr_f32 = parse_hex(argv[6]);
            const uint32_t p_inh_f32 = parse_hex(argv[7]);
            const uint32_t p_inh_arr = parse_hex(argv[8]);
            const uint32_t p_sc_u32 = parse_hex(argv[9]);
            const uint32_t p_sc_f32 = parse_hex(argv[10]);

            uint32_t uval = 0;
            float fval = 0.0f;
            check(api_prop_set_u32(sh, &pk, p_arr_u32, 99u) == SC_ERR_INVALID_ARG,
                  "P1-3 set_u32 rejects uint32 array (flags&0x30)");
            check(api_prop_get_u32(&pk, p_arr_u32, &uval) == SC_ERR_INVALID_ARG,
                  "P1-3 get_u32 rejects uint32 array (flags&0x30)");
            check(api_prop_set_f32(sh, &pk, p_arr_f32, 9.5f) == SC_ERR_INVALID_ARG,
                  "P1-3 set_f32 rejects float array (flags&0x30)");
            check(api_prop_get_f32(&pk, p_arr_f32, &fval) == SC_ERR_INVALID_ARG,
                  "P1-3 get_f32 rejects float array (flags&0x30)");
            check(api_prop_set_u32(sh, &pk, p_inh_f32, 77u) == SC_ERR_INVALID_ARG,
                  "P1-3 set_u32 rejects inherited mpParent float");
            check(api_prop_set_u32(sh, &pk, p_inh_arr, 77u) == SC_ERR_INVALID_ARG,
                  "P1-3 set_u32 rejects inherited mpParent uint32 array");

            uint32_t orig_u = 0;
            float orig_f = 0.0f;
            check(api_prop_get_u32(&pk, p_sc_u32, &orig_u) == SC_OK && orig_u == 42u,
                  "P1-3 get_u32 reads scalar uint32 (42)");
            check(api_prop_get_f32(&pk, p_sc_f32, &orig_f) == SC_OK && orig_f > 3.4f && orig_f < 3.6f,
                  "P1-3 get_f32 reads scalar float (3.5)");
            check(api_prop_set_u32(sh, &pk, p_sc_u32, 1234u) == SC_OK, "P1-3 set_u32 updates scalar uint32");
            check(api_prop_set_f32(sh, &pk, p_sc_f32, 7.25f) == SC_OK, "P1-3 set_f32 updates scalar float");
            check(api_prop_get_u32(&pk, p_sc_u32, &uval) == SC_OK && uval == 1234u,
                  "P1-3 get_u32 reads back 1234");
            check(api_prop_get_f32(&pk, p_sc_f32, &fval) == SC_OK && fval > 7.2f && fval < 7.3f,
                  "P1-3 get_f32 reads back 7.25");

            check(api_unregister_mod(sh) == SC_OK, "unregister selftest prop mod");
            sh = SC_MOD_HANDLE_INVALID;
            check(api_prop_get_u32(&pk, p_sc_u32, &uval) == SC_OK && uval == 42u,
                  "P1-3 unload restores original scalar uint32 (42)");
            check(api_prop_get_f32(&pk, p_sc_f32, &fval) == SC_OK && fval > 3.4f && fval < 3.6f,
                  "P1-3 unload restores original scalar float (3.5)");
        } else {
            // 1. P2-3: peer_id bounds check in api_peer_mod_status
            ScPeerModInfo pmi{};
            pmi.struct_size = (uint32_t)sizeof(pmi);
            check(api_peer_mod_status(SC_MAX_PLAYERS, "example.hello_coop", &pmi) == SC_ERR_INVALID_ARG,
                  "P2-3 api_peer_mod_status rejects SC_MAX_PLAYERS");
            check(api_peer_mod_status(999u, "example.hello_coop", &pmi) == SC_ERR_INVALID_ARG,
                  "P2-3 api_peer_mod_status rejects 999");

            // 2. P2-10: UPE audit add, affects_gameplay=0 removal, and unload cleanup
            uint64_t gp0 = 0, as0 = 0, gp1 = 0, gp2 = 0, gp3 = 0, gp4 = 0;
            check(api_dbpf_gameplay_hash(&gp0, &as0) == SC_OK, "baseline gameplay hash");
            ScResourceKey uk{0x12345678u, tgi::kTypeProp, 0x02B9F662u}; // GameplayCritical group
            check(api_prop_override_audit_add(sh, &uk, 0x0A0B0C0Du, 0xDEADBEEFCAFEBABEull, 1u) == SC_OK,
                  "UPE audit add affects_gameplay=1");
            check(api_dbpf_gameplay_hash(&gp1, nullptr) == SC_OK && gp1 != gp0,
                  "UPE audit changes gameplay hash");
            check(api_prop_override_audit_add(sh, &uk, 0x0A0B0C0Du, 0ull, 0u) == SC_OK,
                  "UPE audit clear affects_gameplay=0");
            check(api_dbpf_gameplay_hash(&gp2, nullptr) == SC_OK && gp2 == gp0,
                  "UPE audit clear restores baseline hash");
            check(api_prop_override_audit_add(sh, &uk, 0x0A0B0C0Du, 0x1122334455667788ull, 1u) == SC_OK,
                  "UPE audit re-add before unload");
            check(api_dbpf_gameplay_hash(&gp3, nullptr) == SC_OK && gp3 != gp0,
                  "UPE audit re-add changes hash");

            // 3. P2-9: on_mod_sync SYNC_OPTION host_synced guard
            ScModOptionDef loc_opt{};
            loc_opt.struct_size = (uint32_t)sizeof(loc_opt);
            loc_opt.key = "local_only";
            loc_opt.label = "Local";
            loc_opt.kind = SC_OPT_TOGGLE;
            loc_opt.default_val = 1;
            loc_opt.host_synced = 0;
            ScModOptionDef syn_opt{};
            syn_opt.struct_size = (uint32_t)sizeof(syn_opt);
            syn_opt.key = "host_only";
            syn_opt.label = "Synced";
            syn_opt.kind = SC_OPT_TOGGLE;
            syn_opt.default_val = 1;
            syn_opt.host_synced = 1;
            check(api_ui_register_option(sh, &loc_opt, nullptr, nullptr, nullptr) == SC_OK, "reg local_only");
            check(api_ui_register_option(sh, &syn_opt, nullptr, nullptr, nullptr) == SC_OK, "reg host_only");
            {
                std::lock_guard<std::mutex> lk(g_mu);
                uint32_t mh = mod_id_hash(sinfo.id);
                int32_t clamped = -1;
                std::shared_ptr<CallbackBox<ScOptionChangedFn>> cb;
                check(!apply_sync_option_locked(mh, "local_only", 0, clamped, cb),
                      "P2-9 SYNC_OPTION rejects local-only option");
                check(apply_sync_option_locked(mh, "host_only", 0, clamped, cb) && clamped == 0,
                      "P2-9 SYNC_OPTION applies host_synced option");
            }
            int32_t lv = -1, sv = -1;
            check(api_ui_get_option_int(sh, "local_only", &lv) == SC_OK && lv == 1,
                  "P2-9 local_only value preserved (1)");
            check(api_ui_get_option_int(sh, "host_only", &sv) == SC_OK && sv == 0,
                  "P2-9 host_only value updated (0)");

            // 4. P1-3: Stock SporeCoop.package PropertyList array & wrong-type rejection
            ScResourceKey cat_key{0x11C77D4Cu, tgi::kTypeProp, 0x06B38241u};  // SporeCoop.package category.prop
            ScResourceKey item_key{0x0BA43291u, tgi::kTypeProp, 0x4E5892EBu}; // SporeCoop.package item.prop
            uint32_t tmp_u = 0;
            float tmp_f = 0.0f;
            check(api_prop_set_u32(sh, &cat_key, 0x744717C1u, 1u) == SC_ERR_INVALID_ARG,
                  "P1-3 stock key-array set_u32 rejected");
            check(api_prop_get_u32(&cat_key, 0x744717C1u, &tmp_u) == SC_ERR_INVALID_ARG,
                  "P1-3 stock key-array get_u32 rejected");
            check(api_prop_set_f32(sh, &item_key, 0x06397993u, 1.0f) == SC_ERR_INVALID_ARG,
                  "P1-3 stock bool set_f32 rejected");
            check(api_prop_get_f32(&item_key, 0x06397993u, &tmp_f) == SC_ERR_INVALID_ARG,
                  "P1-3 stock bool get_f32 rejected");

            check(api_unregister_mod(sh) == SC_OK, "unregister selftest mod");
            sh = SC_MOD_HANDLE_INVALID;
            check(api_dbpf_gameplay_hash(&gp4, nullptr) == SC_OK && gp4 == gp0,
                  "P2-10 unregister cleans up UPE audits");
        }
        if (sh != SC_MOD_HANDLE_INVALID)
            api_unregister_mod(sh);
        if (fails.empty()) {
            say("selftest: OK");
            return 0;
        }
        for (const auto& f : fails)
            say("selftest FAIL: " + f);
        return 1;
    }
    say("usage: coop.mods [list | enable <id> | disable <id> | rescan | policy <warn|strict|allow> | diff | diag | test_rpc <msg>]");
    return 0;
}

} // namespace

// ---------------------------------------------------------------- Exported C Entry Point

extern "C" SC_MOD_EXPORT const ScModApi* SC_CDECL sporecoop_get_api(uint32_t min_abi_version, uint32_t* out_abi_version)
{
    if (out_abi_version)
        *out_abi_version = SC_MOD_ABI_VERSION;
    if (!g_initialized.load(std::memory_order_acquire))
        return nullptr;
    if (min_abi_version > SC_MOD_ABI_VERSION)
        return nullptr;
    return &g_api;
}

// ---------------------------------------------------------------- Public Host Runtime API

void sync_session_authority()
{
    if (g_ctx.sess && g_ctx.sess->connected()) {
        const uint32_t role = (g_ctx.sess->role() == net::Role::Host) ? SC_ROLE_HOST : SC_ROLE_GUEST;
        modsdk_hooks::set_session_authority(role, static_cast<uint32_t>(g_ctx.sess->my_id()));
    } else {
        modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
    }
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    (void)g_store_reg;
    g_H = host;
    g_M = mod;
    g_ctx = std::move(ctx);
    if (g_H && g_H->sym) {
        a_RmPtr = g_H->sym("Resource::ResourceManager_ptr");
        a_OpNew = g_H->sym("Memory::operator_new_named");
        a_DbCtor = g_H->sym("Resource::DatabasePackedFile::ctor");
        a_PropMgrGet = g_H->sym("App::IPropManager::Get");
        a_GetPropList = g_H->sym("App::cPropManager::GetPropertyList");
        a_PropGetUInt32 = g_H->sym("App::Property::GetUInt32");
        a_PropGetFloat = g_H->sym("App::Property::GetFloat");
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        load_ini_prefs_locked();
        g_host_policy = g_policy;
    }
    sync_session_authority();
    modsdk_hooks::set_entity_despawn_cb(on_entity_despawn_cb);
    poll_memory_status_now();
    g_mem_last_poll = g_H ? g_H->time_seconds() : 0.0;

    savestrip::add_filter(savestrip_obj_filter);
    savestrip::add_key_filter(savestrip_key_filter);
    savestrip::add_save_game_hooks(savestrip_before_save, savestrip_after_save);

    if (g_H && g_M) {
        g_H->command_add(
            g_M, "coop.mods",
            "coop.mods [list | enable <id> | disable <id> | rescan | policy <warn|strict|allow> | diff | diag | test_rpc <msg>] - SporeCoop Modding SDK manager",
            cmd_coop_mods, nullptr, SK_CMD_MAIN_THREAD);
    }
    g_initialized.store(true, std::memory_order_release);
}

void load_all()
{
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    prune_stale_sdk_shadows();
    scan_and_load_disk_mods(true);
    poll_memory_status_now();
}

void tick(double now, float dt)
{
    if (!g_initialized.load(std::memory_order_acquire))
        return;

    // 0. Keep low-level hook session authority synced and schedule deferred .package mounts outside Present().
    sync_session_authority();
    if (g_pending_pkg_mount.load(std::memory_order_acquire) && get_resource_manager() != nullptr) {
        if (sk_inside_frame(g_H)) {
            if (g_H && sk_can_run_outside_frame(g_H) &&
                !g_pkg_mount_queued.exchange(true, std::memory_order_acq_rel)) {
                g_H->run_outside_frame(mount_pending_packages_task, nullptr);
            }
        } else {
            mount_pending_managed_packages();
        }
    }

    // 1. Throttled 32-bit virtual memory & 4GB/LAA status refresh (~5 s).
    if (now - g_mem_last_poll >= kMemPollIntervalSec) {
        g_mem_last_poll = now;
        poll_memory_status_now();
    }

    // 2. Keep store cache hydrated whenever a world store opens.
    {
        const uint32_t cur_ser = store::serial();
        std::lock_guard<std::mutex> lk(g_mu);
        if (cur_ser != g_last_store_serial)
            hydrate_store_from_disk_locked();
    }

    // 3. Fire SC_HOOK_SESSION_START once when entering a connected session.
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    bool fire_session_start = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (in_sess && !g_session_started) {
            g_session_started = true;
            fire_session_start = true;
        }
        if (in_sess)
            g_session_tick++;
    }
    if (fire_session_start && modsdk_hooks::has_hooks(SC_HOOK_SESSION_START)) {
        ScEvSessionStart ev{};
        ev.struct_size = sizeof(ev);
        ev.role = g_ctx.sess->role() == net::Role::Host ? SC_ROLE_HOST : SC_ROLE_GUEST;
        ev.local_peer_id = g_ctx.sess->my_id();
        ev.peer_count = (uint32_t)g_ctx.sess->players().size();
        ev.is_rivals = (g_ctx.is_rivals && g_ctx.is_rivals()) ? 1u : 0u;
        modsdk_hooks::dispatch(SC_HOOK_SESSION_START, &ev);
    }

    // 4. Poll registered mod hotkeys (only when game window focused & UI/chat input not blocked).
    if (g_hotkey_count.load(std::memory_order_acquire) != 0u) {
        HWND gw = g_H ? reinterpret_cast<HWND>(g_H->game_window()) : nullptr;
        bool allowed = (!gw || GetForegroundWindow() == gw) && !(g_ctx.input_blocked && g_ctx.input_blocked());
        struct Fire {
            std::shared_ptr<CallbackBox<ScHotkeyFn>> cb;
            std::string action_id;
        };
        std::vector<Fire> fires;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            bool shift = (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
            bool ctrl = (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0;
            bool alt = (GetAsyncKeyState(VK_MENU) & 0x8000) != 0;
            for (auto& hk : g_hotkeys) {
                bool down = allowed && ((GetAsyncKeyState((int)hk.vk_code) & 0x8000) != 0);
                if (down) {
                    bool mods_ok = (((hk.mod_mask & SC_KEYMOD_SHIFT) != 0) == shift) &&
                                   (((hk.mod_mask & SC_KEYMOD_CTRL) != 0) == ctrl) &&
                                   (((hk.mod_mask & SC_KEYMOD_ALT) != 0) == alt);
                    if (mods_ok && !hk.was_down && hk.cb && hk.cb->fn)
                        fires.push_back({hk.cb, hk.action_id});
                }
                hk.was_down = down;
            }
        }
        for (const auto& f : fires) {
            if (f.cb && f.cb->fn && !f.cb->removed.load(std::memory_order_acquire))
                f.cb->fn(f.cb->user, f.action_id.c_str());
        }
    }

    // 5. Fast-path dispatch SC_HOOK_TICK and SC_HOOK_WORLD_TICK.
    const uint32_t raw_m = g_ctx.mode ? g_ctx.mode() : 0u;
    const uint32_t stg = (uint32_t)stage_from_mode(raw_m);
    const uint8_t is_h = (g_ctx.sess && g_ctx.sess->role() == net::Role::Host && g_ctx.sess->connected()) ? 1u : 0u;
    if (modsdk_hooks::has_hooks(SC_HOOK_TICK)) {
        ScEvTick ev{};
        ev.struct_size = sizeof(ev);
        ev.stage = stg;
        ev.now_seconds = now;
        ev.dt_seconds = dt;
        ev.is_host = is_h;
        ev.in_session = in_sess ? 1u : 0u;
        ev.frame_index = g_H ? g_H->frame_index() : 0ull;
        modsdk_hooks::dispatch(SC_HOOK_TICK, &ev);
    }
    const uint32_t wid = g_ctx.world ? g_ctx.world() : 0u;
    if (wid != 0 && modsdk_hooks::has_hooks(SC_HOOK_WORLD_TICK)) {
        ScEvWorldTick ev{};
        ev.struct_size = sizeof(ev);
        ev.stage = stg;
        ev.now_seconds = now;
        ev.dt_seconds = dt;
        ev.world_id = wid;
        ev.is_host = is_h;
        modsdk_hooks::dispatch(SC_HOOK_WORLD_TICK, &ev);
    }
}

void on_overlay(void* d3d_dev)
{
    if (!g_initialized.load(std::memory_order_acquire) || !modsdk_hooks::has_hooks(SC_HOOK_OVERLAY))
        return;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            m->overlay_text_used = 0;
            m->overlay_tris_used = 0;
        }
    }
    int sw = 0, sh = 0;
    if (g_H && g_H->screen_size)
        g_H->screen_size(&sw, &sh);
    ScEvOverlay ev{};
    ev.struct_size = sizeof(ev);
    ev.stage = (uint32_t)stage_from_mode(g_ctx.mode ? g_ctx.mode() : 0u);
    ev.screen_w = sw;
    ev.screen_h = sh;
    ev.d3d9_device = d3d_dev;
    g_in_overlay.store(true, std::memory_order_release);
    modsdk_hooks::dispatch(SC_HOOK_OVERLAY, &ev);
    g_in_overlay.store(false, std::memory_order_release);
}

void on_stage_change(uint32_t prev_mode, uint32_t new_mode)
{
    if (!g_initialized.load(std::memory_order_acquire) || !modsdk_hooks::has_hooks(SC_HOOK_STAGE_CHANGE))
        return;
    ScEvStageChange ev{};
    ev.struct_size = sizeof(ev);
    ev.prev_stage = (uint32_t)stage_from_mode(prev_mode);
    ev.new_stage = (uint32_t)stage_from_mode(new_mode);
    ev.prev_raw_mode = prev_mode;
    ev.new_raw_mode = new_mode;
    modsdk_hooks::dispatch(SC_HOOK_STAGE_CHANGE, &ev);
}

void shutdown()
{
    if (!g_initialized.exchange(false, std::memory_order_acq_rel))
        return;

    struct UnloadItem {
        ScModHandle handle;
        int load_order;
        void (SC_CDECL *on_unload)(void);
        HMODULE module;
        std::wstring shadow_path;
        std::string id;
    };
    std::vector<UnloadItem> items;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            if (m->handle != SC_MOD_HANDLE_INVALID || m->module) {
                items.push_back(
                    {m->handle, m->load_order_index, m->on_unload, m->module, m->shadow_dll_w, m->manifest.id});
            }
        }
    }
    // Reverse load order teardown.
    std::sort(items.begin(), items.end(),
              [](const UnloadItem& a, const UnloadItem& b) { return a.load_order > b.load_order; });

    for (const auto& it : items)
        teardown_loaded_mod(it.handle, it.on_unload, it.module, it.shadow_path, it.id, false);

    // Safely unregister any managed .package DBs from IResourceManager (never destroy in-flight DBs).
    std::vector<void*> dbs_to_unreg;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& [_, db] : g_mounted_mod_dbs)
            if (db)
                dbs_to_unreg.push_back(db);
        g_mounted_mod_dbs.clear();
    }
    if (!dbs_to_unreg.empty()) {
        if (void* rm = get_resource_manager()) {
            ModRmListLock lock(rm);
            for (void* db : dbs_to_unreg)
                skg::vcall<bool>(rm, 0x50 / 4, false, db, 0);
        }
    }

    g_pending_pkg_mount.store(false, std::memory_order_release);
    g_pkg_mount_queued.store(false, std::memory_order_release);
    g_hotkey_count.store(0u, std::memory_order_release);
    modsdk_hooks::clear_all();
    {
        DroppedCallbacks dropped;
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& ch : g_channels)
            if (ch.cb) {
                ch.cb->removed.store(true, std::memory_order_release);
                dropped.channels.push_back(std::move(ch.cb));
            }
        for (auto& s : g_kv_subs)
            if (s.cb) {
                s.cb->removed.store(true, std::memory_order_release);
                dropped.kv_subs.push_back(std::move(s.cb));
            }
        for (auto& s : g_ext_subs)
            if (s.cb) {
                s.cb->removed.store(true, std::memory_order_release);
                dropped.ext_subs.push_back(std::move(s.cb));
            }
        for (auto& hk : g_hotkeys)
            if (hk.cb) {
                hk.cb->removed.store(true, std::memory_order_release);
                dropped.hotkeys.push_back(std::move(hk.cb));
            }
        for (auto& m : g_mods) {
            for (auto& o : m->options)
                if (o.cb) {
                    o.cb->removed.store(true, std::memory_order_release);
                    dropped.options.push_back(std::move(o.cb));
                }
            if (m->diag_cb) {
                m->diag_cb->removed.store(true, std::memory_order_release);
                dropped.diags.push_back(std::move(m->diag_cb));
            }
        }
        g_mods.clear();
        g_packages.clear();
        g_channels.clear();
        g_kv_subs.clear();
        g_ext_subs.clear();
        g_hotkeys.clear();
        g_peer_manifests.clear();
        g_peer_reports.clear();
        g_net_limiter.clear();
        g_manifest_limiter.clear();
        g_sync_kv.clear();
        g_entity_ext.clear();
        g_world_store_cache.clear();
        g_player_store_cache.clear();
        g_prop_saved.clear();
        g_upe_audits.clear();
    }
}

// ---------------------------------------------------------------- Handshake & Wire Handlers

net::ModHandshakeDigest build_handshake_digest()
{
    std::lock_guard<std::mutex> lk(g_mu);
    auto entries = build_local_manifest_entries_locked();
    auto audits = collect_upe_audits_locked();
    return modsdk::build_handshake_digest(entries, g_policy, audits);
}

bool check_incoming_handshake(const std::string& peer_name, bool peer_has_mods,
                              const net::ModHandshakeDigest& peer_mods, std::string& reject_reason)
{
    (void)peer_name;
    net::ModHandshakeDigest local = build_handshake_digest();
    MismatchPolicy pol = MismatchPolicy::Warn;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        pol = g_policy;
    }
    if (pol != MismatchPolicy::Strict)
        return true;

    if (local.required_count == 0) {
        if (!peer_has_mods)
            return true; // 100% compat with 0.8.6-0.8.18 peers when host has no required mods
        if (peer_mods.required_count > 0) {
            reject_reason = "host runs vanilla (strict mod policy), guest has " +
                            std::to_string(peer_mods.required_count) + " required mod(s)";
            return false;
        }
        return true;
    }

    if (!peer_has_mods) {
        reject_reason = "host requires " + std::to_string(local.required_count) +
                        " gameplay mod(s) under Strict policy; update SporeCoop and install the host's mod list";
        return false;
    }
    if (peer_mods.required_count != local.required_count || peer_mods.required_set_hash != local.required_set_hash) {
        reject_reason = "required mod list mismatch under Strict host policy (host requires " +
                        std::to_string(local.required_count) + " mod(s))";
        return false;
    }
    return true;
}

void on_peer_connected(uint8_t peer_id)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess || !g_ctx.sess->connected())
        return;
    sync_session_authority();
    send_manifest_to_peer(peer_id, wire::mods::MF_NONE, 0u, "");
    if (g_ctx.sess->role() == net::Role::Host && peer_id != 0)
        push_host_sync_state_to_peer(peer_id);
}

void on_mod_manifest(uint8_t from, net::Reader& r)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess)
        return;
    const double now = g_H ? g_H->time_seconds() : 0.0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_manifest_limiter.allow(from, now)) {
            static uint32_t mf_drops = 0;
            if (++mf_drops <= 5 || mf_drops % 50 == 0) {
                if (g_H && g_M)
                    g_H->log(g_M, SK_WARN, "modsdk: rate-limited MSG_MOD_MANIFEST from peer %u (%u drops)", from,
                             mf_drops);
            }
            return;
        }
    }
    wire::mods::ModManifestMsg msg;
    if (!msg.read(r))
        return;

    const bool is_host = g_ctx.sess->role() == net::Role::Host;
    ModMatchReport report;
    MismatchPolicy cur_policy = MismatchPolicy::Warn;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        cur_policy = g_policy;
        g_peer_manifests[from] = msg.entries;
        auto local = build_local_manifest_entries_locked();
        if (is_host) {
            report = compute_mod_diff(local, msg.entries, g_policy);
        } else {
            if (from == 0)
                g_host_policy = (MismatchPolicy)msg.mismatch_policy;
            report = compute_mod_diff(msg.entries, local, g_host_policy);
        }
        g_peer_reports[from] = report;
    }

    std::string pname = g_ctx.sess->name_of(from);
    if (g_H && g_M)
        g_H->log(g_M, SK_INFO, "modsdk: manifest from %s (peer %u, %zu mods): %s", pname.c_str(), from,
                 msg.entries.size(), report.summary.c_str());

    if (is_host) {
        if (!report.allow_join && cur_policy == MismatchPolicy::Strict) {
            std::string kick_msg = "Mod mismatch (strict host policy): " + report.summary;
            if (g_ctx.feed_kind)
                g_ctx.feed_kind(pname + " kicked: " + report.summary, "leave");
            g_ctx.sess->kick(from, kick_msg);
            return;
        }
        if (report.overall_status == OverallMatchStatus::Mismatch && g_ctx.feed_kind)
            g_ctx.feed_kind("Mod mismatch with " + pname + ": " + report.summary, "info");
        if (!(msg.msg_flags & wire::mods::MF_IS_ACK)) {
            uint8_t flags = (uint8_t)(wire::mods::MF_IS_ACK | wire::mods::MF_HAS_DIFF |
                                      (report.allow_join ? wire::mods::MF_COMPAT_OK : wire::mods::MF_MISMATCH));
            send_manifest_to_peer(from, flags, (uint8_t)report.overall_status, report.summary);
        }
    } else if (from == 0) {
        if (report.overall_status == OverallMatchStatus::Mismatch && g_ctx.feed_kind)
            g_ctx.feed_kind("Mod mismatch with host: " + report.summary, "info");
    }
}

void on_mod_net(uint8_t from, net::Reader& r)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess)
        return;
    wire::mods::ModNetPacket pkt;
    if (!pkt.read(r))
        return;

    const double now = g_H ? g_H->time_seconds() : 0.0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_net_limiter.allow(from, pkt.mod_id_hash, pkt.payload.size() + 13u, now)) {
            static uint32_t drops = 0;
            if (++drops <= 5 || drops % 100 == 0) {
                if (g_H && g_M)
                    g_H->log(g_M, SK_WARN, "modsdk: rate-limited MSG_MOD_NET from peer %u mod=0x%08X (%u drops)",
                             from, pkt.mod_id_hash, drops);
            }
            return;
        }
    }

    const bool is_host = g_ctx.sess->role() == net::Role::Host;
    if (is_host) {
        pkt.sender_peer = from; // Authoritative sender stamping
        const bool is_diag = (pkt.mod_id_hash == mod_id_hash(kDiagRpcModId) && pkt.channel_id == kDiagRpcChannelId);
        {
            std::lock_guard<std::mutex> lk(g_mu);
            // P0-1: Reject Host relay/delivery for unknown mod_id_hash not loaded/registered on Host
            // (except built-in kDiagRpcModId) to prevent N-1 broadcast amplification.
            if (!is_diag) {
                bool known_active = false;
                if (ModRecord* mod = find_mod_by_hash_locked(pkt.mod_id_hash))
                    known_active = (mod->enabled && mod->loaded);
                for (const auto& ch : g_channels) {
                    if (ch.mod_id_hash == pkt.mod_id_hash) {
                        known_active = true;
                        if (ch.id == pkt.channel_id && (ch.flags & SC_NET_CH_HOST_ONLY_SEND))
                            return;
                    }
                }
                if (!known_active) {
                    static uint32_t unk_drops = 0;
                    if (++unk_drops <= 5 || unk_drops % 100 == 0) {
                        if (g_H && g_M)
                            g_H->log(g_M, SK_WARN,
                                     "modsdk: rejected MSG_MOD_NET from peer %u for unknown/unloaded mod 0x%08X", from,
                                     pkt.mod_id_hash);
                    }
                    return;
                }
            }
        }
        const uint8_t route = pkt.flags & wire::mods::NF_ROUTE_MASK;
        const bool reliable = (pkt.flags & wire::mods::NF_RELIABLE) != 0;
        if (route == wire::mods::NF_TO_HOST) {
            deliver_local_mod_net(pkt);
        } else if (route == wire::mods::NF_BROADCAST) {
            deliver_local_mod_net(pkt);
            net::Writer w;
            pkt.write(w);
            if (reliable) {
                g_ctx.sess->broadcast_reliable(net::MSG_MOD_NET, w, from);
            } else {
                for (const auto& p : g_ctx.sess->players())
                    if (p.id != 0 && p.id != from)
                        g_ctx.sess->send_unreliable_to(p.id, net::MSG_MOD_NET, w);
            }
        } else if (route == wire::mods::NF_TO_PEER) {
            if (pkt.target_peer == 0) {
                deliver_local_mod_net(pkt);
            } else if (pkt.target_peer != from) {
                net::Writer w;
                pkt.write(w);
                if (reliable)
                    g_ctx.sess->send_reliable_to(pkt.target_peer, net::MSG_MOD_NET, w);
                else
                    g_ctx.sess->send_unreliable_to(pkt.target_peer, net::MSG_MOD_NET, w);
            }
        }
    } else if (from == 0) {
        deliver_local_mod_net(pkt);
    }
}

void on_mod_sync(uint8_t from, net::Reader& r)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess)
        return;
    if (g_ctx.sess->role() == net::Role::Host || from != 0)
        return; // Host-authoritative only
    wire::mods::ModSyncMsg msg;
    if (!msg.read(r))
        return;

    if (msg.subkind == wire::mods::SYNC_OPTION) {
        if (msg.key.rfind("kv:", 0) == 0) {
            std::string real_key = msg.key.substr(3);
            std::vector<std::shared_ptr<CallbackBox<ScSyncKvFn>>> subs;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto& kv_map = g_sync_kv[msg.mod_id_hash];
                if (kv_map.find(real_key) == kv_map.end() && kv_map.size() >= kMaxSyncKvPerMod)
                    return;
                auto& ent = kv_map[real_key];
                if (msg.seq != 0 && ent.seq != 0 && msg.seq < ent.seq)
                    return;
                ent.data = msg.value;
                ent.seq = msg.seq;
                for (const auto& s : g_kv_subs) {
                    if (s.mod_id_hash == msg.mod_id_hash && s.cb && s.cb->fn &&
                        (s.prefix.empty() || std::string_view(real_key).rfind(s.prefix, 0) == 0))
                        subs.push_back(s.cb);
                }
            }
            for (const auto& cb : subs) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, real_key.c_str(), msg.value.empty() ? nullptr : msg.value.data(),
                           (uint32_t)msg.value.size(), msg.seq);
            }
            return;
        }
        if (msg.value.size() < 4)
            return;
        int32_t val = 0;
        memcpy(&val, msg.value.data(), 4);
        std::shared_ptr<CallbackBox<ScOptionChangedFn>> cb;
        bool applied = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            applied = apply_sync_option_locked(msg.mod_id_hash, msg.key, val, val, cb);
        }
        if (applied && cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
            cb->fn(cb->user, msg.key.c_str(), val);
    } else if (msg.subkind == wire::mods::SYNC_ENTITY_EXT) {
        std::vector<std::shared_ptr<CallbackBox<ScExtStateFn>>> subs;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            auto& ent_map = g_entity_ext[msg.mod_id_hash];
            if (ent_map.find(msg.target_net_id) == ent_map.end() && ent_map.size() >= kMaxExtEntitiesPerMod)
                return;
            auto& key_map = ent_map[msg.target_net_id];
            if (key_map.find(msg.key) == key_map.end() && key_map.size() >= kMaxExtKeysPerEntity)
                return;
            key_map[msg.key] = msg.value;
            for (const auto& s : g_ext_subs) {
                if (s.mod_id_hash == msg.mod_id_hash && s.cb && s.cb->fn &&
                    (s.prefix.empty() || std::string_view(msg.key).rfind(s.prefix, 0) == 0))
                    subs.push_back(s.cb);
            }
        }
        for (const auto& cb : subs) {
            if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                cb->fn(cb->user, msg.target_net_id, msg.key.c_str(), msg.value.empty() ? nullptr : msg.value.data(),
                       (uint32_t)msg.value.size());
        }
    } else if (msg.subkind == wire::mods::SYNC_LIMIT_GUARD) {
        if (msg.value.size() >= 4 && msg.target_net_id < (uint32_t)SC_LIMIT_COUNT) {
            uint32_t cap = 0;
            memcpy(&cap, msg.value.data(), 4);
            modsdk_hooks::limit_request(kRemoteSyncOwner, (ScLimitKind)msg.target_net_id, cap);
        }
    } else if (msg.subkind == wire::mods::SYNC_WORLD_STORE) {
        if (msg.key.empty() || msg.key.size() > 128u || msg.value.size() > SC_STORE_MAX_MOD_BYTES)
            return;
        std::lock_guard<std::mutex> lk(g_mu);
        if (ModRecord* mod = find_mod_by_hash_locked(msg.mod_id_hash)) {
            auto& kv_map = g_world_store_cache[mod->manifest.id];
            auto prev = kv_map.find(msg.key);
            std::vector<uint8_t> old_val;
            bool had_old = (prev != kv_map.end());
            if (had_old)
                old_val = prev->second;
            kv_map[msg.key] = msg.value;
            std::vector<uint8_t> blob;
            if (!encode_kv_blob(kv_map, blob)) {
                if (had_old)
                    kv_map[msg.key] = std::move(old_val);
                else
                    kv_map.erase(msg.key);
            }
        }
    }
}

// ---------------------------------------------------------------- Autosave, HUD & Diagnostics

bool autosave_inhibited()
{
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& m : g_mods)
        if (m->inhibit_autosave)
            return true;
    return false;
}

const char* autosave_inhibit_reason()
{
    thread_local std::string reason;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& m : g_mods) {
        if (m->inhibit_autosave) {
            reason = m->inhibit_reason.empty() ? ("inhibited by mod " + m->manifest.id) : m->inhibit_reason;
            return reason.c_str();
        }
    }
    return nullptr;
}

std::vector<std::pair<std::string, uint32_t>> hud_extra_lines(size_t max_lines)
{
    std::vector<std::pair<std::string, uint32_t>> out;
    if (max_lines == 0)
        return out;
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& m : g_mods) {
        for (const auto& [slot, val] : m->hud_lines) {
            if (!val.first.empty()) {
                out.push_back(val);
                if (out.size() >= max_lines)
                    return out;
            }
        }
    }
    return out;
}

std::string hud_extra_line(uint32_t* out_argb)
{
    auto lines = hud_extra_lines(1u);
    if (lines.empty())
        return {};
    if (out_argb)
        *out_argb = lines[0].second;
    return lines[0].first;
}

std::string diag_summary()
{
    std::string out;
    char buf[256];
    std::vector<std::pair<std::string, std::shared_ptr<CallbackBox<ScDiagContextFn>>>> custom_diags;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto lim = g_net_limiter.stats();
        snprintf(buf, sizeof buf,
                 "modsdk: policy=%s mods=%zu pkgs=%zu mounted_pkgs=%zu upe_audits=%zu collisions=%u "
                 "va=%u/%uMB(free=%uMB,maxblk=%uMB,laa=%u) net_rx=%llu/%lluB(drop=%llu) diag_rpc=%u/%u\n",
                 mismatch_policy_name(g_policy), g_mods.size(), g_packages.size(), g_mounted_mod_dbs.size(),
                 g_upe_audits.size(), g_hook_collisions, g_mem_status.used_va_mb, g_mem_status.total_va_mb,
                 g_mem_status.free_va_mb, g_mem_status.largest_free_block_mb, (unsigned)g_mem_status.laa_enabled,
                 (unsigned long long)lim.accepted_packets, (unsigned long long)lim.accepted_bytes,
                 (unsigned long long)lim.dropped_packets, g_diag_rpc_sent, g_diag_rpc_recv);
        out += buf;
        if (const char* active = modsdk_hooks::active_callback_mod_id()) {
            out += std::string("  active_hook_mod=") + active + "\n";
        }
        for (const auto& m : g_mods) {
            if (m->img_base && m->img_size) {
                snprintf(buf, sizeof buf, "  sdk_dll %s v%s range=0x%08X..0x%08X hash=%s\n", m->manifest.id.c_str(),
                         m->manifest.version.c_str(), (unsigned)m->img_base, (unsigned)(m->img_base + m->img_size),
                         hash64_short(m->content_hash64).c_str());
                out += buf;
            } else if (m->has_conflict || m->is_external_info) {
                snprintf(buf, sizeof buf, "  mod %s kind=%s status=%s%s%s\n", m->manifest.id.c_str(),
                         mod_kind_name(m->manifest.kind), m->has_conflict ? "conflict" : "external",
                         m->conflict_reason.empty() ? "" : " reason=", m->conflict_reason.c_str());
                out += buf;
            }
            if (m->diag_cb && m->diag_cb->fn)
                custom_diags.emplace_back(m->manifest.id, m->diag_cb);
        }
    }
    for (const auto& [id, cb] : custom_diags) {
        if (!cb || !cb->fn || cb->removed.load(std::memory_order_acquire))
            continue;
        const char* txt = cb->fn(cb->user);
        if (txt && *txt)
            out += "  [" + id + "] " + txt + "\n";
    }
    return out;
}

std::string fault_attribution(const char* fault_arg)
{
    if (const char* active = modsdk_hooks::active_callback_mod_id())
        return std::string("active SDK hook callback: ") + active;
    if (!fault_arg || !*fault_arg)
        return {};
    // Parse leading hex fault address if present ("0x12345678 ..." or "12345678 ...")
    uintptr_t addr = (uintptr_t)strtoul(fault_arg, nullptr, 16);
    if (addr == 0)
        return {};
    std::lock_guard<std::mutex> lk(g_mu);
    for (const auto& m : g_mods) {
        if (m->img_base && m->img_size && addr >= m->img_base && addr < m->img_base + m->img_size)
            return "fault inside SDK mod DLL: " + m->manifest.id + " v" + m->manifest.version;
    }
    return {};
}

// ---------------------------------------------------------------- The 7 UI-Facing Functions

coop_ui::mods_layout::ModsSnapshot ui_snapshot()
{
    using namespace coop_ui::mods_layout;
    ModsSnapshot snap;
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    snap.in_session = in_sess;
    snap.is_host = is_host;

    std::vector<net::PlayerInfo> players;
    if (in_sess)
        players = g_ctx.sess->players();

    std::lock_guard<std::mutex> lk(g_mu);
    snap.mismatch_policy = (int)g_policy;
    snap.mem = make_mem_health((int)g_mem_status.used_va_mb, (int)g_mem_status.total_va_mb,
                               (int)g_mem_status.free_va_mb, (int)g_mem_status.largest_free_block_mb,
                               g_mem_status.laa_enabled != 0);

    const std::string cur_lang = to_lower_ascii(i18n::lang_code(i18n::lang()));
    auto tr_mod = [&](const ModRecord& rec, const std::string& key) -> std::string {
        if (key.empty() || cur_lang.empty())
            return key;
        auto lit = rec.i18n_strings.find(cur_lang);
        if (lit != rec.i18n_strings.end()) {
            auto kit = lit->second.find(key);
            if (kit != lit->second.end() && !kit->second.empty())
                return kit->second;
        }
        return key;
    };

    snap.entries.reserve(g_mods.size());
    for (const auto& m : g_mods) {
        ModUiEntry e;
        e.id = m->manifest.id;
        e.name = m->manifest.name;
        e.version = m->manifest.version;
        e.author = m->manifest.author;
        e.description = tr_mod(*m, m->manifest.description);
        if (m->is_external_info || m->manifest.kind == ModKind::ExternalLoader)
            e.kind = kModKindExternal;
        else if (m->manifest.kind == ModKind::Package || m->is_package_entry)
            e.kind = kModKindPackage;
        else
            e.kind = kModKindSdk;

        e.tier = (int)m->manifest.tier;
        e.enabled = m->enabled;
        e.toggleable = m->toggleable;
        e.restart_needed = m->restart_needed;
        e.hash_short = hash64_short(m->content_hash64);
        e.path_hint = m->path_hint;
        e.conflict_reason = m->conflict_reason;
        e.claims = m->manifest.claims;
        for (const auto& dep : m->manifest.dependencies)
            e.dependencies.push_back(dep.min_version.empty() ? dep.id : (dep.id + ">=" + dep.min_version));

        // Peer matrix
        bool any_peer_mismatch = false;
        if (in_sess && !m->is_external_info) {
            uint8_t my_id = g_ctx.sess->my_id();
            for (const auto& p : players) {
                if (p.id == my_id)
                    continue;
                const bool peer_is_host_from_guest = (!is_host && p.id == 0u);
                auto rit = g_peer_reports.find(p.id);
                // P2-8: On Guest in 3-4p sessions, manifests are exchanged star-wise with Host (peer 0),
                // so skip other Guests unless we actually hold a comparison report for them.
                if (!is_host && p.id != 0u && rit == g_peer_reports.end())
                    continue;
                // On Host or for active local mods, show every connected peer; for locally disabled/unloaded
                // mods on Guest, still check whether Host requires this mod!
                if (!m->enabled || !m->loaded) {
                    if (!peer_is_host_from_guest)
                        continue;
                }
                ModPeerEntry pe;
                pe.peer_name = p.name;
                if (rit == g_peer_reports.end()) {
                    if (!m->enabled || !m->loaded)
                        continue;
                    pe.status_code = kPeerPending;
                    pe.detail = p.name + ": Pending";
                } else {
                    bool found_d = false;
                    for (const auto& d : rit->second.entries) {
                        if (d.id == e.id) {
                            found_d = true;
                            PeerModStatus eff = d.status;
                            const std::string& remote_ver = peer_is_host_from_guest ? d.host_version : d.peer_version;
                            if (peer_is_host_from_guest) {
                                // g_peer_reports[0] = diff(host, local): invert Missing <-> Extra when describing Host.
                                if (eff == PeerModStatus::Missing)
                                    eff = PeerModStatus::Extra;
                                else if (eff == PeerModStatus::Extra)
                                    eff = PeerModStatus::Missing;
                            }
                            switch (eff) {
                            case PeerModStatus::Matched:
                                pe.status_code = kPeerOk;
                                pe.detail = p.name + ": OK";
                                break;
                            case PeerModStatus::ClientOnly:
                                pe.status_code = kPeerOptional;
                                pe.detail = p.name + ": Client-Only";
                                break;
                            case PeerModStatus::Missing:
                                pe.status_code =
                                    (m->manifest.tier == ModTier::GameplaySync) ? kPeerMissing : kPeerOptional;
                                pe.detail = p.name + ": Missing";
                                if (m->manifest.tier == ModTier::GameplaySync)
                                    any_peer_mismatch = true;
                                break;
                            case PeerModStatus::Extra:
                                pe.status_code =
                                    (m->manifest.tier == ModTier::GameplaySync) ? kPeerMismatch : kPeerOptional;
                                pe.version_note = remote_ver.empty() ? std::string() : ("v" + remote_ver);
                                pe.detail = p.name + (peer_is_host_from_guest ? ": Required" : ": Extra") +
                                            (pe.version_note.empty() ? "" : (" " + pe.version_note));
                                if (m->manifest.tier == ModTier::GameplaySync)
                                    any_peer_mismatch = true;
                                break;
                            case PeerModStatus::VersionMismatch:
                                pe.status_code = kPeerMismatch;
                                pe.version_note = remote_ver.empty() ? std::string() : ("v" + remote_ver);
                                pe.detail = p.name + ": " + (pe.version_note.empty() ? "Version mismatch" : pe.version_note);
                                any_peer_mismatch = true;
                                break;
                            case PeerModStatus::HashMismatch:
                                pe.status_code = kPeerMismatch;
                                pe.version_note = "hash";
                                pe.detail = p.name + ": Hash mismatch";
                                any_peer_mismatch = true;
                                break;
                            }
                            break;
                        }
                    }
                    if (!found_d) {
                        if (!m->enabled || !m->loaded)
                            continue;
                        pe.status_code = m->manifest.tier == ModTier::ClientOnly ? kPeerOptional : kPeerOk;
                        pe.detail = p.name + (m->manifest.tier == ModTier::ClientOnly ? ": Client-Only" : ": OK");
                    }
                }
                e.peers.push_back(std::move(pe));
            }
        }

        // Row status
        if (m->is_hazard)
            e.status = ModRowStatus::Error;
        else if (m->is_external_info)
            e.status = ModRowStatus::ExternalInfo;
        else if (m->has_conflict)
            e.status = ModRowStatus::Conflict;
        else if (m->restart_needed)
            e.status = ModRowStatus::RestartRequired;
        else if (any_peer_mismatch)
            e.status = ModRowStatus::Mismatch;
        else if (!m->enabled)
            e.status = ModRowStatus::Disabled;
        else if (m->manifest.tier == ModTier::ClientOnly)
            e.status = ModRowStatus::ClientOnly;
        else
            e.status = ModRowStatus::Active;

        // Declarative options (dynamically translated through mod's registered i18n table for live lang switching)
        for (const auto& o : m->options) {
            ModUiOption uo;
            uo.key = o.decl.key;
            uo.label = tr_mod(*m, o.decl.label);
            uo.tooltip = tr_mod(*m, o.tooltip);
            uo.kind = (int)o.decl.kind;
            uo.value = o.value;
            uo.min_val = o.decl.min_val;
            uo.max_val = o.decl.max_val;
            uo.choices.reserve(o.decl.choices.size());
            for (const auto& ch : o.decl.choices)
                uo.choices.push_back(tr_mod(*m, ch));
            uo.host_synced = o.decl.host_synced;
            uo.editable = !o.decl.host_synced || !in_sess || is_host;
            e.options.push_back(std::move(uo));
        }

        snap.entries.push_back(std::move(e));
    }

    // P1-3: On Guest, synthesize missing-from-local Host mods into ui_snapshot() as ModRowStatus::Mismatch
    // (non-toggleable) so Guests immediately see every Host mod they need to install.
    if (in_sess && !is_host) {
        auto hrit = g_peer_reports.find(0u);
        if (hrit != g_peer_reports.end()) {
            std::string host_name = "Host";
            for (const auto& p : players) {
                if (p.id == 0u && !p.name.empty()) {
                    host_name = p.name;
                    break;
                }
            }
            for (const auto& d : hrit->second.entries) {
                if (d.status != PeerModStatus::Missing)
                    continue;
                if (find_mod_by_id_locked(d.id) != nullptr)
                    continue; // Already represented above (e.g. locally disabled)
                ModUiEntry e;
                e.id = d.id;
                e.name = d.id;
                e.version = d.host_version;
                if (d.kind == ModKind::Package)
                    e.kind = kModKindPackage;
                else if (d.kind == ModKind::ExternalLoader)
                    e.kind = kModKindExternal;
                else
                    e.kind = kModKindSdk;
                e.tier = (int)d.tier;
                e.status = ModRowStatus::Mismatch;
                e.enabled = false;
                e.toggleable = false;
                e.restart_needed = false;
                e.hash_short = hash64_short(d.host_hash64);
                e.path_hint = "Host mod (not installed locally)";
                e.conflict_reason = (d.tier == ModTier::GameplaySync)
                                        ? "Required by host (missing locally)"
                                        : "Installed on host (missing locally)";
                ModPeerEntry pe;
                pe.peer_name = host_name;
                pe.status_code = kPeerMissing;
                pe.version_note = d.host_version.empty() ? std::string() : ("v" + d.host_version);
                pe.detail = host_name + ": Missing" + (pe.version_note.empty() ? "" : (" " + pe.version_note));
                e.peers.push_back(std::move(pe));
                snap.entries.push_back(std::move(e));
            }
        }
    }

    recompute_snapshot_counts(snap);
    return snap;
}

bool ui_toggle_mod(const std::string& id, bool enable, std::string& err)
{
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_id_locked(id);
    if (!mod) {
        err = "Mod not found: " + id;
        return false;
    }
    if (!mod->toggleable) {
        err = "This entry cannot be toggled here (managed externally or in Data/)";
        return false;
    }
    mod->enabled = enable;
    if (enable)
        g_disabled_ids.erase(id);
    else
        g_disabled_ids.insert(id);
    mod->restart_needed = (mod->enabled != mod->loaded);
    persist_disabled_ids_locked();
    return true;
}

bool ui_set_policy(int policy, std::string& err)
{
    if (policy < 0 || policy > 2) {
        err = "Invalid mismatch policy";
        return false;
    }
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    if (in_sess && !is_host) {
        err = "Only the host can change the mod mismatch policy";
        return false;
    }
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_policy = (MismatchPolicy)policy;
        g_host_policy = g_policy;
        persist_policy_locked();
        auto local = build_local_manifest_entries_locked();
        for (const auto& [pid, pmods] : g_peer_manifests)
            g_peer_reports[pid] = compute_mod_diff(local, pmods, g_policy);
    }
    if (is_host) {
        for (const auto& p : g_ctx.sess->players())
            if (p.id != 0)
                send_manifest_to_peer(p.id, wire::mods::MF_NONE, 0u, "");
    }
    return true;
}

bool ui_set_option(const std::string& id, const std::string& key, int value, std::string& err)
{
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;

    std::shared_ptr<CallbackBox<ScOptionChangedFn>> cb;
    bool host_synced = false;
    uint32_t mod_hash = 0;
    int32_t clamped = value;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_id_locked(id);
        if (!mod) {
            err = "Mod not found: " + id;
            return false;
        }
        OptionRuntime* opt = nullptr;
        for (auto& o : mod->options) {
            if (o.decl.key == key) {
                opt = &o;
                break;
            }
        }
        if (!opt) {
            err = "Option not found: " + key;
            return false;
        }
        if (opt->decl.host_synced && in_sess && !is_host) {
            err = "Host-synced option can only be changed by the host";
            return false;
        }
        clamped = clamp_option_value(opt->decl, value);
        opt->value = clamped;
        host_synced = opt->decl.host_synced;
        mod_hash = mod->id_hash;
        cb = opt->cb;
        if (g_H && g_M && sk_host_has(g_H, config_set_str)) {
            std::string sec = "mod." + mod->manifest.id;
            std::string k = "opt." + opt->decl.key;
            char b[32];
            snprintf(b, sizeof b, "%d", (int)clamped);
            g_H->config_set_str(g_M, sec.c_str(), k.c_str(), b);
        }
    }
    if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
        cb->fn(cb->user, key.c_str(), clamped);
    if (host_synced && is_host)
        broadcast_option_sync(mod_hash, key, clamped);
    return true;
}

void ui_rescan()
{
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    // P1-7: Never LoadLibraryW DLLs live mid-session; only allow loading newly discovered mods pre-session.
    scan_and_load_disk_mods(!in_sess);
    poll_memory_status_now();
    if (in_sess) {
        if (g_ctx.sess->role() == net::Role::Host) {
            for (const auto& p : g_ctx.sess->players())
                if (p.id != 0)
                    send_manifest_to_peer(p.id, wire::mods::MF_NONE, 0u, "");
        } else {
            send_manifest_to_peer(0, wire::mods::MF_NONE, 0u, "");
        }
    }
}

std::string ui_copy_modlist()
{
    std::string text;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto entries = build_local_manifest_entries_locked();
        const ModMatchReport* rep = g_peer_reports.empty() ? nullptr : &g_peer_reports.begin()->second;
        text = format_modlist_clipboard(entries, COOP_VERSION, rep);
        auto ui_mem = coop_ui::mods_layout::make_mem_health((int)g_mem_status.used_va_mb, (int)g_mem_status.total_va_mb,
                                                            (int)g_mem_status.free_va_mb,
                                                            (int)g_mem_status.largest_free_block_mb,
                                                            g_mem_status.laa_enabled != 0);
        text += coop_ui::mods_layout::format_mem_health(
                    ui_mem, i18n::tr("RAM"), i18n::tr("GB"), i18n::tr("4GB OK"), i18n::tr("NO 4GB PATCH!"),
                    i18n::tr("LOW RAM"), i18n::tr("CRITICAL RAM!")) +
                "\n";
    }
    std::wstring wtext = widen_utf8(text);
    if (!wtext.empty() && OpenClipboard(nullptr)) {
        EmptyClipboard();
        size_t bytes = (wtext.size() + 1u) * sizeof(wchar_t);
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hmem) {
            if (void* ptr = GlobalLock(hmem)) {
                memcpy(ptr, wtext.c_str(), bytes);
                GlobalUnlock(hmem);
            }
            if (!SetClipboardData(CF_UNICODETEXT, hmem))
                GlobalFree(hmem);
        }
        CloseClipboard();
    }
    return text;
}

void ui_open_folder()
{
    std::wstring dir = coop_mods_dir_w();
    if (dir.empty())
        return;
    CreateDirectoryW(dir.c_str(), nullptr);
    ShellExecuteW(nullptr, L"explore", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

} // namespace modsdk
