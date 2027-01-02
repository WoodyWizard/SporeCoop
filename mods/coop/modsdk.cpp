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
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <limits>
#include <list>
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
#include "net/compat.h"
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

// SDK v1.1 runtime bounds
constexpr size_t kBlobMemMaxBytes = 64u * 1024u * 1024u;
constexpr size_t kBlobMemMaxEntries = 64u;
constexpr uint64_t kBlobDiskMaxBytes = 256ull * 1024ull * 1024ull;
constexpr size_t kBlobDiskMaxEntries = 512u;
constexpr size_t kMaxPendingBlobReqs = 64u;
constexpr size_t kMaxPendingBlobReqsPerMod = 16u;
constexpr size_t kMaxBlobTxActivePerPeer = 8u;
constexpr size_t kMaxBlobTxActiveTotal = 32u;
constexpr size_t kMaxBlobTxChunksPerTickPerPeer = 8u;
constexpr size_t kMaxBlobAdvertised = 512u;
constexpr size_t kMaxBlobAdvertisedPerPeer = 128u;
constexpr size_t kMaxRelayedBlobReqs = 64u;
constexpr size_t kMaxWorldObjectsPerGuestPerMod = WorldObjectStore::kMaxPerMod / 2u;
constexpr size_t kMaxWorldObjectsAllGuestsPerMod = (WorldObjectStore::kMaxPerMod * 3u) / 4u;
constexpr size_t kMaxSidecarsPerGuestPerMod = CreationSidecarRegistry::kMaxPerMod / 2u;
constexpr size_t kMaxSidecarsAllGuestsPerMod = (CreationSidecarRegistry::kMaxPerMod * 3u) / 4u;
constexpr double kBlobStaleSec = 30.0;
constexpr double kPuppetExtSendIntervalSec = 0.05; // 20 Hz
constexpr double kPuppetExtKeepaliveSec = 1.0;
constexpr const char* kWobjSnapshotSentinelId = "sporecoop.wobj";
constexpr const char* kPuppetExtFallbackModId = "sporecoop.puppet";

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
    copy_utf8_trunc(dst, cap, src);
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

std::wstring canonical_path_lower(const std::wstring& path)
{
    if (path.empty())
        return {};
    wchar_t buf[MAX_PATH * 4] = {};
    DWORD n = GetFullPathNameW(path.c_str(), (DWORD)std::size(buf), buf, nullptr);
    if (n > 0 && n < std::size(buf))
        return to_lower_w(std::wstring_view(buf, n));
    return to_lower_w(path);
}

void ensure_dir_tree(const std::wstring& dir)
{
    if (dir.empty())
        return;
    size_t pos = 0;
    if (dir.size() >= 2 && dir[1] == L':')
        pos = 3;
    else if (dir.size() >= 2 && (dir[0] == L'\\' || dir[0] == L'/') && (dir[1] == L'\\' || dir[1] == L'/'))
        pos = 2;
    while (pos <= dir.size()) {
        size_t next = dir.find_first_of(L"\\/", pos);
        std::wstring sub = (next == std::wstring::npos) ? dir : dir.substr(0, next);
        if (!sub.empty())
            CreateDirectoryW(sub.c_str(), nullptr);
        if (next == std::wstring::npos)
            break;
        pos = next + 1;
    }
}

bool write_file_atomic(const std::wstring& path, const uint8_t* data, size_t len)
{
    static std::atomic<uint32_t> s_tmp_seq{0u};
    if (len > 0 && !data)
        return false;
    uint32_t seq = ++s_tmp_seq;
    std::wstring tmp =
        path + L".tmp." + std::to_wstring((unsigned long)GetCurrentProcessId()) + L"." + std::to_wstring(seq);
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    bool ok = true;
    size_t written = 0;
    while (written < len) {
        DWORD chunk = (DWORD)std::min<size_t>(len - written, 65536u);
        DWORD n = 0;
        if (!WriteFile(h, data + written, chunk, &n, nullptr) || n != chunk) {
            ok = false;
            break;
        }
        written += n;
    }
    if (ok)
        ok = FlushFileBuffers(h) != 0;
    CloseHandle(h);
    if (!ok) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool read_file_exact_bytes(const std::wstring& path, size_t max_bytes, std::vector<uint8_t>& out, bool& out_not_found)
{
    out.clear();
    out_not_found = false;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        out_not_found = (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND);
        return false;
    }
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(h, &sz) || sz.QuadPart < 0 || (uint64_t)sz.QuadPart > (uint64_t)max_bytes) {
        CloseHandle(h);
        return false;
    }
    const size_t total = (size_t)sz.QuadPart;
    out.resize(total);
    size_t got = 0;
    bool ok = true;
    while (got < total) {
        DWORD want = (DWORD)std::min<size_t>(total - got, 65536u);
        DWORD rd = 0;
        if (!ReadFile(h, out.data() + got, want, &rd, nullptr) || rd == 0) {
            ok = false;
            break;
        }
        got += rd;
    }
    CloseHandle(h);
    if (!ok || got != total) {
        out.clear();
        return false;
    }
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

struct PackageRecord {
    ScPackageInfo info{};
    std::wstring full_path;
};

struct ModRecord {
    ScModHandle handle = SC_MOD_HANDLE_INVALID;
    ModManifest manifest;
    uint32_t id_hash = 0;
    std::wstring dir_w;
    std::wstring src_dll_w;
    std::wstring shadow_dll_w;
    std::vector<std::wstring> pkg_files_w;
    std::vector<PackageRecord> running_pkg_records;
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
    bool disk_update_pending = false;
    bool deferred_for_pkg_deps = false;
    bool has_conflict = false;
    std::string conflict_reason;
    uint32_t flags = 0;
    uint64_t content_hash64 = 0;
    uint64_t asset_hash64 = 0;
    uint64_t pending_content_hash64 = 0;
    uint64_t pending_asset_hash64 = 0;
    std::string pending_version;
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

// SDK v1.1 runtime structs
struct BlobMemCache {
    struct Entry {
        std::shared_ptr<const std::vector<uint8_t>> data;
        std::list<uint64_t>::iterator lru_it;
    };
    std::list<uint64_t> lru; // front = MRU, back = LRU
    std::map<uint64_t, Entry> entries;
    size_t total_bytes = 0;

    std::shared_ptr<const std::vector<uint8_t>> get_shared(uint64_t hash)
    {
        auto it = entries.find(hash);
        if (it == entries.end())
            return {};
        lru.splice(lru.begin(), lru, it->second.lru_it);
        return it->second.data;
    }

    bool get(uint64_t hash, std::vector<uint8_t>& out)
    {
        auto sp = get_shared(hash);
        if (!sp)
            return false;
        out = *sp;
        return true;
    }

    bool has(uint64_t hash, uint32_t* out_size = nullptr)
    {
        auto it = entries.find(hash);
        if (it == entries.end())
            return false;
        lru.splice(lru.begin(), lru, it->second.lru_it);
        if (out_size)
            *out_size = (uint32_t)it->second.data->size();
        return true;
    }

    void put(uint64_t hash, std::shared_ptr<const std::vector<uint8_t>> data)
    {
        if (hash == 0 || !data || data->empty() || data->size() > SC_BLOB_MAX_BYTES)
            return;
        auto it = entries.find(hash);
        if (it != entries.end()) {
            total_bytes -= it->second.data->size();
            it->second.data = std::move(data);
            total_bytes += it->second.data->size();
            lru.splice(lru.begin(), lru, it->second.lru_it);
        } else {
            lru.push_front(hash);
            total_bytes += data->size();
            entries.emplace(hash, Entry{std::move(data), lru.begin()});
        }
        while ((entries.size() > kBlobMemMaxEntries || total_bytes > kBlobMemMaxBytes) && entries.size() > 1u) {
            uint64_t victim = lru.back();
            lru.pop_back();
            auto vit = entries.find(victim);
            if (vit != entries.end()) {
                total_bytes -= vit->second.data->size();
                entries.erase(vit);
            }
        }
    }

    void erase(uint64_t hash)
    {
        auto it = entries.find(hash);
        if (it == entries.end())
            return;
        total_bytes -= it->second.data->size();
        lru.erase(it->second.lru_it);
        entries.erase(it);
    }

    void clear()
    {
        lru.clear();
        entries.clear();
        total_bytes = 0;
    }
};

struct PendingBlobReq {
    uint64_t req_id = 0;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    uint64_t blob_hash64 = 0;
    uint8_t requested_peer = 0;
    uint32_t received_bytes = 0;
    uint32_t total_bytes = 0;
    double last_activity = 0.0;
    std::shared_ptr<CallbackBox<ScBlobCallbackFn>> cb;
};

struct BlobTxDesc {
    uint8_t wire_dest = 0;
    uint8_t sender_peer = 0;
    uint8_t target_peer = 0;
    uint8_t flags = wire::mods::BF_NONE;
    uint32_t mod_id_hash = 0;
    uint64_t blob_hash64 = 0;
    uint32_t total_bytes = 0;
    uint16_t chunk_count = 0;
    uint16_t next_chunk = 0;
    std::shared_ptr<const std::vector<uint8_t>> data;
};

struct RelayedBlobReq {
    uint8_t requester_peer = 0;
    uint8_t target_peer = 0;
    uint32_t mod_id_hash = 0;
    uint64_t blob_hash64 = 0;
    double timestamp_sec = 0.0;
    uint16_t chunks_relayed = 0;
};

struct LocalPuppetExt {
    bool has_value = false;
    bool dirty = false;
    bool last_sent_non_zero = false;
    uint32_t mod_id_hash = 0;
    uint32_t custom_flags = 0;
    float f[3] = {0.f, 0.f, 0.f};
    uint32_t seq = 0;
    double last_send_sec = -100.0;
};

struct WorldObjSub {
    uint64_t handle = SC_WOBJ_SUB_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>> cb;
};

struct SidecarSub {
    uint64_t handle = SC_SIDECAR_SUB_INVALID;
    ScModHandle owner = SC_MOD_HANDLE_INVALID;
    uint32_t mod_id_hash = 0;
    std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>> cb;
};

struct SidecarIndexKey {
    uint32_t mod_id_hash = 0;
    uint32_t creation_instance = 0;
    uint32_t creation_group = 0;
    bool operator<(const SidecarIndexKey& o) const
    {
        if (mod_id_hash != o.mod_id_hash)
            return mod_id_hash < o.mod_id_hash;
        if (creation_instance != o.creation_instance)
            return creation_instance < o.creation_instance;
        return creation_group < o.creation_group;
    }
};

struct DiagBlobCbState {
    uint64_t hash = 0;
    int32_t status = -1;
    uint32_t rx = 0;
    uint32_t total = 0;
    uint32_t progress_hits = 0;
    bool done = false;
};

// ---------------------------------------------------------------- Globals

const SkHost* g_H = nullptr;
SkMod* g_M = nullptr;
Ctx g_ctx{};
std::atomic<bool> g_initialized{false};
std::atomic<bool> g_shutting_down{false};
std::atomic<bool> g_in_overlay{false};
std::atomic<uint32_t> g_hotkey_count{0u};
std::atomic<bool> g_pending_pkg_mount{false};
std::atomic<bool> g_pkg_mount_queued{false};
std::atomic<bool> g_pending_dll_after_pkg{false};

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
std::vector<std::string> g_resolved_load_order;
std::vector<PackageRecord> g_packages;
std::map<std::wstring, void*> g_mounted_mod_dbs; // canonical lowercase path -> Resource::DatabasePackedFile*
int g_next_pkg_prio_off = 0;
std::set<std::string> g_disabled_ids;
int g_last_disabled_chunks = 0;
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
ManifestPageLimiter g_manifest_page_limiter;
ManifestPageAssembler g_manifest_assembler;
uint32_t g_local_manifest_seq = 0;
BlobTransferLimiter g_blob_rx_limiter;
BlobTransferLimiter g_blob_tx_limiter(480.0 * 1024.0, 512.0 * 1024.0);
ManifestPageLimiter g_blob_ctrl_limiter(16.0, 32.0);
ManifestPageLimiter g_blob_announce_limiter(4.0, 16.0);
BlobTransferAssembler g_blob_assembler;
BlobMemCache g_blob_mem_cache;
std::vector<PendingBlobReq> g_pending_blob_reqs;
std::deque<BlobTxDesc> g_blob_tx_descs;
std::vector<RelayedBlobReq> g_relayed_blob_reqs;
std::map<std::pair<uint32_t, uint64_t>, std::set<uint8_t>> g_blob_advertised;
uint64_t g_next_blob_req_id = 1ull;
LocalPuppetExt g_local_puppet_ext;
std::map<uint8_t, uint32_t> g_peer_puppet_ext_seq;
WorldObjectStore g_world_objects;
std::vector<WorldObjSub> g_wobj_subs;
uint64_t g_next_wobj_sub_handle = 1ull;
CreationSidecarRegistry g_sidecars;
std::map<SidecarIndexKey, uint32_t> g_sidecar_owners;
std::map<std::pair<uint32_t, uint32_t>, std::set<uint32_t>> g_sidecars_by_creation;
std::vector<SidecarSub> g_sidecar_subs;
uint64_t g_next_sidecar_sub_handle = 1ull;
uint32_t g_sync_auth_drops = 0u;
DiagBlobCbState g_diag_blob_cb{};
std::map<uint32_t, std::map<std::string, SyncKvEntry>> g_sync_kv;
std::map<uint32_t, std::map<uint32_t, std::map<std::string, std::vector<uint8_t>>>> g_entity_ext;
uint64_t g_session_tick = 0;
bool g_session_started = false;
uint32_t g_last_world_id = 0;
StoreCacheBinding g_store_cache;

struct PendingWorldTransition {
    bool pending = false;
    int8_t to_stage = -1;
    uint32_t to_world_serial = 0;
};
PendingWorldTransition g_pending_world_transition;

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

// Simulated native bridge mods registered via `coop.mods sim_native` (cleaned up on shutdown).
std::map<std::string, ScModHandle> g_sim_native_mods;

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
void load_sdk_dlls_in_order(const std::vector<std::string>& order, bool deferred_pass);
MismatchPolicy effective_policy_locked();
void restore_props_for_mod(ScModHandle owner);
void teardown_loaded_mod(ScModHandle handle, void(SC_CDECL *on_unload)(void), HMODULE module,
                         const std::wstring& shadow_path, const std::string& id, bool clear_record_fields);
std::wstring mods_root_w();
void on_creation_transfer_observer(uint32_t direction, uint32_t peer_id, const ScResourceKey& creation_key);

// ---------------------------------------------------------------- SDK v1.1 Peer Version, Blob Cache & Path Helpers

bool peer_supports_mods_v11(uint8_t peer_id)
{
    if (!g_ctx.sess || !g_ctx.sess->connected())
        return false;
    bool has = false;
    std::vector<net::FamilyRev> fams;
    if (g_ctx.sess->role() == net::Role::Host) {
        if (!g_ctx.sess->peer_families(peer_id, has, fams))
            return false;
    } else {
        if (peer_id != 0)
            return false;
        if (!g_ctx.sess->host_families(has, fams))
            return false;
    }
    return net::compat::has_minor(fams, has, (uint8_t)net::Family::mods, 1u, 1u);
}

bool mod_sync_subkind_allowed(uint8_t subkind, bool is_host, uint8_t from)
{
    if (subkind > wire::mods::SYNC_MAX)
        return false;
    if (subkind <= wire::mods::SYNC_WORLD_STORE) {
        // v1.0 Host-authoritative subkinds (0..3): accepted ONLY on Client from Host (peer 0).
        return !is_host && from == 0u;
    }
    // v1.1 bidirectional subkinds (4..6): Client accepts only from Host (0); Host accepts only from Guests (1..3).
    if (!is_host)
        return from == 0u;
    return from != 0u && from < SC_MAX_PLAYERS;
}

std::wstring blob_cache_dir_w(bool create)
{
    wchar_t appdata[MAX_PATH] = {};
    std::wstring dir;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata)) && appdata[0]) {
        dir = std::wstring(appdata) + L"\\Spore\\SporeCoop\\blob_cache";
    } else {
        std::wstring mr = mods_root_w();
        if (!mr.empty())
            dir = mr + L"\\coop_blob_cache";
    }
    if (create && !dir.empty())
        ensure_dir_tree(dir);
    return dir;
}

std::wstring blob_disk_path_w(uint64_t blob_hash64, bool create_dir)
{
    std::wstring dir = blob_cache_dir_w(create_dir);
    if (dir.empty() || blob_hash64 == 0ull)
        return {};
    return dir + L"\\" + widen_utf8(hash64_full(blob_hash64)) + L".bin";
}

void prune_blob_disk_cache(const std::wstring& dir, uint64_t keep_hash64)
{
    if (dir.empty())
        return;
    struct DiskBlobItem {
        std::wstring path;
        uint64_t size = 0;
        uint64_t mtime = 0;
        bool keep = false;
    };
    const std::wstring keep_name = keep_hash64 ? to_lower_w(widen_utf8(hash64_full(keep_hash64)) + L".bin") : std::wstring();
    std::vector<DiskBlobItem> items;
    uint64_t total_bytes = 0;
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((dir + L"\\*.bin").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            continue;
        uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        uint64_t mt = ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime;
        std::wstring name_lo = to_lower_w(fd.cFileName);
        total_bytes += sz;
        items.push_back({dir + L"\\" + fd.cFileName, sz, mt, !keep_name.empty() && name_lo == keep_name});
    } while (FindNextFileW(h, &fd));
    FindClose(h);

    if (items.size() <= kBlobDiskMaxEntries && total_bytes <= kBlobDiskMaxBytes)
        return;
    std::sort(items.begin(), items.end(), [](const DiskBlobItem& a, const DiskBlobItem& b) {
        return a.mtime < b.mtime; // oldest first
    });
    size_t count = items.size();
    for (const auto& it : items) {
        if (count <= kBlobDiskMaxEntries && total_bytes <= kBlobDiskMaxBytes)
            break;
        if (it.keep)
            continue;
        if (DeleteFileW(it.path.c_str())) {
            total_bytes = total_bytes >= it.size ? (total_bytes - it.size) : 0ull;
            if (count > 0)
                count--;
        }
    }
}

void blob_cache_put(uint64_t blob_hash64, const uint8_t* bytes, size_t len)
{
    if (blob_hash64 == 0ull || !bytes || len == 0 || len > SC_BLOB_MAX_BYTES)
        return;
    {
        auto sp = std::make_shared<const std::vector<uint8_t>>(bytes, bytes + len);
        std::lock_guard<std::mutex> lk(g_mu);
        g_blob_mem_cache.put(blob_hash64, std::move(sp));
    }
    std::wstring dir = blob_cache_dir_w(true);
    if (!dir.empty()) {
        std::wstring path = dir + L"\\" + widen_utf8(hash64_full(blob_hash64)) + L".bin";
        if (write_file_atomic(path, bytes, len))
            prune_blob_disk_cache(dir, blob_hash64);
    }
}

std::shared_ptr<const std::vector<uint8_t>> blob_cache_load_shared(uint64_t blob_hash64)
{
    if (blob_hash64 == 0ull)
        return {};
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (auto sp = g_blob_mem_cache.get_shared(blob_hash64))
            return sp;
    }
    std::wstring path = blob_disk_path_w(blob_hash64, false);
    if (path.empty())
        return {};
    std::vector<uint8_t> raw;
    bool not_found = false;
    if (!read_file_exact_bytes(path, SC_BLOB_MAX_BYTES, raw, not_found)) {
        if (!not_found)
            DeleteFileW(path.c_str());
        return {};
    }
    if (raw.empty() || content_hash64(raw.data(), raw.size()) != blob_hash64) {
        DeleteFileW(path.c_str());
        return {};
    }
    auto sp = std::make_shared<const std::vector<uint8_t>>(std::move(raw));
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_blob_mem_cache.put(blob_hash64, sp);
    }
    return sp;
}

bool blob_cache_load(uint64_t blob_hash64, std::vector<uint8_t>& out)
{
    out.clear();
    auto sp = blob_cache_load_shared(blob_hash64);
    if (!sp)
        return false;
    out = *sp;
    return true;
}

bool blob_cache_has(uint64_t blob_hash64, uint32_t* out_size = nullptr)
{
    if (blob_hash64 == 0ull)
        return false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_blob_mem_cache.has(blob_hash64, out_size))
            return true;
    }
    auto sp = blob_cache_load_shared(blob_hash64);
    if (!sp)
        return false;
    if (out_size)
        *out_size = (uint32_t)sp->size();
    return true;
}

std::wstring world_files_mod_dir_w(const std::string& mod_id, bool create)
{
    if (mod_id.empty())
        return {};
    uint32_t wid = g_ctx.world ? g_ctx.world() : 0u;
    char wbuf[24];
    snprintf(wbuf, sizeof wbuf, "world_%08x", wid);

    wchar_t appdata[MAX_PATH] = {};
    std::wstring base;
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata)) && appdata[0]) {
        base = std::wstring(appdata) + L"\\Spore\\Games-sporecoop-store";
    } else {
        std::wstring mr = mods_root_w();
        if (!mr.empty())
            base = mr + L"\\coop_store";
    }
    if (base.empty())
        return {};
    std::wstring dir = base + L"\\world_files\\" + widen_utf8(wbuf) + L"\\" + widen_utf8(mod_id);
    if (create)
        ensure_dir_tree(dir);
    return dir;
}

ScWorldObjectState wobj_record_to_sc(const WorldObjectRecord& r)
{
    ScWorldObjectState s{};
    s.struct_size = (uint32_t)sizeof(ScWorldObjectState);
    s.mod_id_hash = r.mod_id_hash;
    s.obj_id = (uint64_t)r.object_id;
    s.type_id = r.type_id;
    s.model_instance = r.model_instance;
    s.model_group = r.model_group;
    s.owner_peer = r.owner_peer;
    s.flags = r.flags;
    for (int i = 0; i < 3; i++)
        s.pos[i] = r.pos[i];
    for (int i = 0; i < 4; i++)
        s.quat[i] = r.rot[i];
    s.scale = r.scale;
    s.planet_id = r.planet_id;
    s.stage_mode = r.model_type;
    s.custom_len = (uint32_t)r.custom_data.size();
    return s;
}

ScCreationSidecarInfo sidecar_record_to_sc(const CreationSidecarRecord& r, uint32_t owner_peer)
{
    ScCreationSidecarInfo info{};
    info.struct_size = (uint32_t)sizeof(ScCreationSidecarInfo);
    info.mod_id_hash = r.mod_id_hash;
    info.creation_key.instance = r.creation_instance;
    info.creation_key.type = r.creation_type;
    info.creation_key.group = r.creation_group;
    info.blob_hash64 = r.blob_hash64;
    info.owner_peer = owner_peer;
    info.meta_len = (uint32_t)r.metadata.size();
    return info;
}

void remove_sidecar_index_for_mod_locked(uint32_t mod_id_hash)
{
    for (auto it = g_sidecar_owners.begin(); it != g_sidecar_owners.end();) {
        if (it->first.mod_id_hash == mod_id_hash) {
            auto cit = g_sidecars_by_creation.find({it->first.creation_instance, it->first.creation_group});
            if (cit != g_sidecars_by_creation.end()) {
                cit->second.erase(mod_id_hash);
                if (cit->second.empty())
                    g_sidecars_by_creation.erase(cit);
            }
            it = g_sidecar_owners.erase(it);
        } else {
            ++it;
        }
    }
}

void broadcast_v11_sync_from_host(const wire::mods::ModSyncMsg& msg, int except_id, bool unreliable)
{
    if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() != net::Role::Host)
        return;
    if (!msg.valid_for_send())
        return;
    net::Writer w;
    msg.write(w);
    for (const auto& p : g_ctx.sess->players()) {
        if (p.id == 0 || (int)p.id == except_id)
            continue;
        if (!peer_supports_mods_v11(p.id))
            continue;
        if (unreliable)
            g_ctx.sess->send_unreliable_to(p.id, net::MSG_MOD_SYNC, w);
        else
            g_ctx.sess->send_reliable_to(p.id, net::MSG_MOD_SYNC, w);
    }
}

void broadcast_v11_blob_from_host(const wire::mods::ModBlobMsg& msg, int except_id)
{
    if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() != net::Role::Host)
        return;
    if (!msg.valid_for_send())
        return;
    net::Writer w;
    msg.write(w);
    for (const auto& p : g_ctx.sess->players()) {
        if (p.id == 0 || (int)p.id == except_id)
            continue;
        if (!peer_supports_mods_v11(p.id))
            continue;
        g_ctx.sess->send_reliable_to(p.id, net::MSG_MOD_BLOB, w);
    }
}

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

bool all_mod_packages_mounted_locked(const ModRecord& rec)
{
    for (const auto& pf : rec.pkg_files_w) {
        if (!g_mounted_mod_dbs.count(to_lower_w(pf)))
            return false;
    }
    return true;
}

std::map<std::string, DepActivationState> build_dep_activation_states_locked()
{
    const bool pkg_pending = g_pending_pkg_mount.load(std::memory_order_acquire);
    std::map<std::string, DepActivationState> states;
    for (const auto& m : g_mods) {
        if (!m || m->is_external_info)
            continue;
        DepActivationState st = DepActivationState::Missing;
        if (m->load_failed || m->has_conflict) {
            st = DepActivationState::Failed;
        } else if (m->loaded) {
            if (!m->pkg_files_w.empty() && !all_mod_packages_mounted_locked(*m) && pkg_pending)
                st = DepActivationState::PendingPackage;
            else
                st = DepActivationState::Active;
        } else if (m->enabled && pkg_pending &&
                   ((!m->pkg_files_w.empty() && !all_mod_packages_mounted_locked(*m)) || m->deferred_for_pkg_deps)) {
            st = DepActivationState::PendingPackage;
        }
        states[m->manifest.id] = st;
    }
    return states;
}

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
        std::set<std::string> visited;
        auto maybe_enqueue = [&](const ModRecord* m) {
            if (!m || !visited.insert(m->manifest.id).second)
                return;
            if (!m->enabled || m->has_conflict || m->load_failed || m->pkg_files_w.empty())
                return;
            bool need_any = false;
            for (const auto& pf : m->pkg_files_w) {
                if (!g_mounted_mod_dbs.count(to_lower_w(pf))) {
                    need_any = true;
                    break;
                }
            }
            if (need_any) {
                work.push_back({m->manifest.id, m->pkg_files_w,
                                m->manifest.kind == ModKind::Package || m->is_managed_pkg});
            }
        };

        // P1-6: Preserve resolved topological load order (dependencies, load_after, load_before).
        for (const auto& id : g_resolved_load_order) {
            maybe_enqueue(find_mod_by_id_locked(id));
        }
        // Deterministically include any remaining managed packages not in g_resolved_load_order.
        std::vector<const ModRecord*> extras;
        for (const auto& m : g_mods) {
            if (m && !visited.count(m->manifest.id) && !m->pkg_files_w.empty())
                extras.push_back(m.get());
        }
        std::sort(extras.begin(), extras.end(),
                  [](const ModRecord* a, const ModRecord* b) { return a->manifest.id < b->manifest.id; });
        for (const ModRecord* m : extras)
            maybe_enqueue(m);
    }

    bool any_deferred = false;
    bool any_newly_mounted = false;
    for (const auto& w : work) {
        // P1-5: Verify no required dependency failed earlier in this mount pass before mounting dependents.
        std::string dep_fail_reason;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* rec = find_mod_by_id_locked(w.id)) {
                for (const auto& dep : rec->manifest.dependencies) {
                    if (dep.optional)
                        continue;
                    ModRecord* dep_rec = find_mod_by_id_locked(dep.id);
                    if (dep_rec && (dep_rec->load_failed || dep_rec->has_conflict)) {
                        dep_fail_reason = "Required dependency '" + dep.id + "' failed to load";
                        break;
                    }
                }
            }
        }
        bool all_ok = dep_fail_reason.empty();
        bool deferred = false;
        std::string first_err = dep_fail_reason;
        if (all_ok) {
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
    if (!any_deferred && g_pending_dll_after_pkg.exchange(false, std::memory_order_acq_rel)) {
        std::vector<std::string> order;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            order = g_resolved_load_order;
        }
        load_sdk_dlls_in_order(order, true);
    }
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
    struct BlobFailNotify {
        std::shared_ptr<CallbackBox<ScBlobCallbackFn>> cb;
        uint64_t hash = 0;
        uint32_t total = 0;
    };
    std::vector<OptNotify> restored_opts;
    std::vector<BlobFailNotify> failed_blobs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_peer_manifests.clear();
        g_peer_reports.clear();
        g_host_policy = g_policy;
        g_net_limiter.clear();
        g_manifest_page_limiter.clear();
        g_manifest_assembler.clear();
        g_blob_rx_limiter.clear();
        g_blob_tx_limiter.clear();
        g_blob_ctrl_limiter.clear();
        g_blob_announce_limiter.clear();
        g_blob_assembler.clear();
        g_blob_tx_descs.clear();
        g_relayed_blob_reqs.clear();
        g_blob_advertised.clear();
        for (auto& req : g_pending_blob_reqs) {
            if (req.cb)
                failed_blobs.push_back({std::move(req.cb), req.blob_hash64, req.total_bytes});
        }
        g_pending_blob_reqs.clear();
        g_local_puppet_ext = {};
        g_peer_puppet_ext_seq.clear();
        g_world_objects.clear_all();
        g_sidecars.clear_all();
        g_sidecar_owners.clear();
        g_sidecars_by_creation.clear();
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
    modsdk_hooks::clear_all_peer_puppet_ext();
    modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
    const bool notify_live = g_initialized.load(std::memory_order_acquire);
    if (notify_live) {
        for (const auto& f : failed_blobs) {
            if (f.cb && f.cb->fn && !f.cb->removed.load(std::memory_order_acquire))
                f.cb->fn(f.cb->user, f.hash, SC_BLOB_ERROR, 0u, f.total, nullptr);
        }
        for (const auto& n : restored_opts) {
            if (n.cb && n.cb->fn && !n.cb->removed.load(std::memory_order_acquire))
                n.cb->fn(n.cb->user, n.key.c_str(), n.val);
        }
    }
}

size_t session_state_held()
{
    std::lock_guard<std::mutex> lk(g_mu);
    return g_peer_manifests.size() + g_peer_reports.size() + g_manifest_assembler.pending_count() +
           g_blob_assembler.active_count() + g_blob_tx_descs.size() + g_relayed_blob_reqs.size() +
           g_pending_blob_reqs.size() + g_blob_advertised.size() + g_peer_puppet_ext_seq.size() +
           g_world_objects.total_count() + g_sidecars.total_count() + g_sync_kv.size() + g_entity_ext.size() +
           (g_session_started ? 1u : 0u);
}

void forget_player_state(uint8_t id)
{
    struct BlobFailNotify {
        std::shared_ptr<CallbackBox<ScBlobCallbackFn>> cb;
        uint64_t hash = 0;
        uint32_t total = 0;
    };
    std::vector<BlobFailNotify> failed_blobs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_peer_manifests.erase(id);
        g_peer_reports.erase(id);
        g_net_limiter.forget_peer(id);
        g_manifest_page_limiter.forget_peer(id);
        g_manifest_assembler.forget_peer(id);
        g_blob_rx_limiter.forget_peer(id);
        g_blob_tx_limiter.forget_peer(id);
        g_blob_ctrl_limiter.forget_peer(id);
        g_blob_announce_limiter.forget_peer(id);
        g_blob_assembler.forget_peer(id);
        g_peer_puppet_ext_seq.erase(id);
        g_blob_tx_descs.erase(std::remove_if(g_blob_tx_descs.begin(), g_blob_tx_descs.end(),
                                             [id](const BlobTxDesc& d) {
                                                 return d.wire_dest == id || d.target_peer == id;
                                             }),
                              g_blob_tx_descs.end());
        g_relayed_blob_reqs.erase(std::remove_if(g_relayed_blob_reqs.begin(), g_relayed_blob_reqs.end(),
                                                 [id](const RelayedBlobReq& r) {
                                                     return r.requester_peer == id || r.target_peer == id;
                                                 }),
                                  g_relayed_blob_reqs.end());
        for (auto it = g_blob_advertised.begin(); it != g_blob_advertised.end();) {
            it->second.erase(id);
            if (it->second.empty())
                it = g_blob_advertised.erase(it);
            else
                ++it;
        }
        for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
            if (it->requested_peer == id) {
                if (it->cb)
                    failed_blobs.push_back({std::move(it->cb), it->blob_hash64, it->total_bytes});
                it = g_pending_blob_reqs.erase(it);
            } else {
                ++it;
            }
        }
    }
    modsdk_hooks::clear_peer_puppet_ext(id);
    if (g_initialized.load(std::memory_order_acquire)) {
        for (const auto& f : failed_blobs) {
            if (f.cb && f.cb->fn && !f.cb->removed.load(std::memory_order_acquire))
                f.cb->fn(f.cb->user, f.hash, SC_BLOB_ERROR, 0u, f.total, nullptr);
        }
    }
}

size_t player_state_held(uint8_t id)
{
    std::lock_guard<std::mutex> lk(g_mu);
    size_t n = g_peer_manifests.count(id) + g_peer_reports.count(id) +
               (g_manifest_assembler.has_pending(id) ? 1u : 0u) + g_peer_puppet_ext_seq.count(id);
    for (const auto& d : g_blob_tx_descs)
        if (d.wire_dest == id || d.target_peer == id)
            n++;
    for (const auto& r : g_relayed_blob_reqs)
        if (r.requester_peer == id || r.target_peer == id)
            n++;
    for (const auto& r : g_pending_blob_reqs)
        if (r.requested_peer == id)
            n++;
    for (const auto& [_, peers] : g_blob_advertised)
        if (peers.count(id))
            n++;
    return n;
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

void hydrate_store_from_disk_locked(bool from_opened_cb = false)
{
    pstore::Store* st = store::world();
    const uint32_t ser = store::serial();
    const bool open = (st != nullptr && ser != 0 && !st->world.empty());
    const auto action = g_store_cache.decide_hydrate(
        open, ser, open ? std::string_view(st->world) : std::string_view{}, from_opened_cb);
    if (action == StoreCacheBinding::HydrateAction::None)
        return;
    if (action == StoreCacheBinding::HydrateAction::ClearClosed) {
        g_world_store_cache.clear();
        g_player_store_cache.clear();
        g_store_cache.commit_closed();
        return;
    }
    if (action == StoreCacheBinding::HydrateAction::ClearAndLoad) {
        g_world_store_cache.clear();
        g_player_store_cache.clear();
    }
    g_store_cache.commit_hydrated(ser, st->world);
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
    if (!g_store_cache.can_save_to(s.world))
        return;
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
            if (!pstore::key_ok(pkey))
                continue;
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
    hydrate_store_from_disk_locked(true);
}

static const bool g_store_reg = store::add({"modsdk", store_save_cb, store_adopt_cb, store_opened_cb, nullptr});

// ---------------------------------------------------------------- Lifecycle Fan-Out Hook

void on_lifecycle_event(const lifecycle::Ctx& c)
{
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    if (c.event == lifecycle::kSessionEnd) {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_session_started = false;
        }
        modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
        if (modsdk_hooks::has_hooks(SC_HOOK_SESSION_END)) {
            ScEvSessionEnd ev{};
            ev.struct_size = sizeof(ev);
            ev.reason = end_path_to_sdk_reason(c.path, false);
            modsdk_hooks::dispatch(SC_HOOK_SESSION_END, &ev);
        }
        return;
    }
    if (c.event == lifecycle::kWorldChange) {
        // P0-2 & P1-2: Do NOT hydrate the still-open previous store or dispatch WORLD_CHANGE/WORLD_ENTER
        // during early frame_observe (before frame_local_update refreshes g_mode/g_world and store::tick()).
        // Clear stale caches, mark store awaiting tick, and defer SDK world hook dispatch to modsdk::tick().
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_world_store_cache.clear();
            g_player_store_cache.clear();
            g_world_objects.clear_all();
            g_store_cache.on_world_change();
            g_pending_world_transition = {true, c.to_stage, c.to_world};
        }
        return;
    }
    if (c.event == lifecycle::kPlayerJoin) {
        if (modsdk_hooks::has_hooks(SC_HOOK_PLAYER_JOIN)) {
            std::string pname = g_ctx.sess ? g_ctx.sess->name_of(c.player) : std::string();
            // P1-1: Expose host persistent store key ("host" / "s:<hex>") consistent with api_get_peer_info().
            std::string pkey = store::key_of(c.player);
            if (pkey.empty() && g_ctx.sess)
                pkey = g_ctx.sess->player_key(c.player);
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
            std::string pkey = store::key_of(c.player);
            if (pkey.empty() && g_ctx.sess)
                pkey = g_ctx.sess->player_key(c.player);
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
    g_last_disabled_chunks = 0;
    g_policy = MismatchPolicy::Warn;
    if (!g_H || !g_M)
        return;
    char pol[64] = {};
    g_H->config_str(g_M, "mods", "policy", "warn", pol, sizeof pol);
    MismatchPolicy parsed = MismatchPolicy::Warn;
    if (parse_mismatch_policy(pol, parsed))
        g_policy = parsed;

    // P1-8: Read numbered INI chunks (`disabled_0`, `disabled_1`, ... each < 800 chars) so 30+ disabled
    // mod IDs never truncate at SporeKit's 1,024-char INI read buffer.
    char cnt_buf[32] = {};
    g_H->config_str(g_M, "mods", "disabled_count", "", cnt_buf, sizeof cnt_buf);
    if (cnt_buf[0] != '\0') {
        char* endp = nullptr;
        long cnt = strtol(cnt_buf, &endp, 10);
        if (endp && *endp == '\0' && cnt >= 0) {
            int n = (int)std::min<long>(cnt, kMaxDisabledChunks);
            g_last_disabled_chunks = n;
            for (int i = 0; i < n; i++) {
                char key[32];
                snprintf(key, sizeof key, "disabled_%d", i);
                char chunk[1024] = {};
                g_H->config_str(g_M, "mods", key, "", chunk, sizeof chunk);
                if (chunk[0] != '\0')
                    decode_disabled_id_csv(chunk, g_disabled_ids);
            }
        }
    } else {
        for (int i = 0; i < kMaxDisabledChunks; i++) {
            char key[32];
            snprintf(key, sizeof key, "disabled_%d", i);
            char chunk[1024] = {};
            g_H->config_str(g_M, "mods", key, "", chunk, sizeof chunk);
            if (chunk[0] == '\0')
                break;
            decode_disabled_id_csv(chunk, g_disabled_ids);
            g_last_disabled_chunks = i + 1;
        }
    }

    // One-time backward-compatible migration of legacy single `disabled` CSV key.
    char legacy[1024] = {};
    g_H->config_str(g_M, "mods", "disabled", "", legacy, sizeof legacy);
    if (legacy[0] != '\0') {
        decode_disabled_id_csv(legacy, g_disabled_ids);
        persist_disabled_ids_locked();
    }
}

void persist_disabled_ids_locked()
{
    if (!g_H || !g_M || !sk_host_has(g_H, config_set_str))
        return;
    std::vector<std::string> chunks = encode_disabled_id_chunks(g_disabled_ids, kDisabledChunkMaxChars);
    if ((int)chunks.size() > kMaxDisabledChunks)
        chunks.resize((size_t)kMaxDisabledChunks);
    const int cur_n = (int)chunks.size();
    char cnt_buf[32];
    snprintf(cnt_buf, sizeof cnt_buf, "%d", cur_n);
    g_H->config_set_str(g_M, "mods", "disabled_count", cnt_buf);
    for (int i = 0; i < cur_n; i++) {
        char key[32];
        snprintf(key, sizeof key, "disabled_%d", i);
        g_H->config_set_str(g_M, "mods", key, chunks[(size_t)i].c_str());
    }
    const int clear_to = std::max(g_last_disabled_chunks, cur_n == 0 ? 1 : cur_n);
    for (int i = cur_n; i < clear_to && i < kMaxDisabledChunks; i++) {
        char key[32];
        snprintf(key, sizeof key, "disabled_%d", i);
        g_H->config_set_str(g_M, "mods", key, "");
    }
    g_H->config_set_str(g_M, "mods", "disabled", "");
    g_last_disabled_chunks = cur_n;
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
    const char* info_ver =
        (SC_STRUCT_HAS(info, ScModInfo, version) && info->version && *info->version) ? info->version : "0.0.0";
    if (!is_valid_mod_version(info_ver))
        return SC_ERR_INVALID_ARG;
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
            if (!target || !target->loaded)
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
                if (!existing->loaded)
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
    std::vector<std::shared_ptr<CallbackBox<ScBlobCallbackFn>>> blob_reqs;
    std::vector<std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>> wobj_subs;
    std::vector<std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>>> sidecar_subs;
    struct PuppetExtResetPending {
        bool clear_local = false;
        bool send_zero_reliable = false;
        uint32_t mod_id_hash = 0;
        uint32_t seq = 0;
    } pext_reset;
};

void apply_puppet_ext_reset(const DroppedCallbacks::PuppetExtResetPending& reset)
{
    if (!reset.clear_local)
        return;
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const uint32_t local_pid = in_sess ? static_cast<uint32_t>(g_ctx.sess->my_id()) : 0u;
    modsdk_hooks::clear_peer_puppet_ext(local_pid);
    if (!reset.send_zero_reliable || !in_sess)
        return;
    wire::mods::PuppetExtPayload pp;
    pp.player_id = static_cast<uint8_t>(local_pid);
    pp.pose_flags = 0u;
    pp.extra[0] = 0.f;
    pp.extra[1] = 0.f;
    pp.extra[2] = 0.f;
    pp.state_id = reset.seq;
    wire::mods::ModSyncMsg msg;
    msg.subkind = wire::mods::SYNC_PUPPET_EXT;
    msg.mod_id_hash = reset.mod_id_hash ? reset.mod_id_hash : mod_id_hash(kPuppetExtFallbackModId);
    msg.target_net_id = local_pid;
    msg.key = "pext";
    msg.seq = reset.seq;
    msg.value = pp.encode();
    if (msg.valid_for_send()) {
        if (g_ctx.sess->role() == net::Role::Host) {
            broadcast_v11_sync_from_host(msg, -1, /*unreliable=*/false);
        } else if (peer_supports_mods_v11(0u)) {
            net::Writer w;
            msg.write(w);
            g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, w);
        }
    }
}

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
    for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.blob_reqs.push_back(std::move(it->cb));
            }
            it = g_pending_blob_reqs.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_wobj_subs.begin(); it != g_wobj_subs.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.wobj_subs.push_back(std::move(it->cb));
            }
            it = g_wobj_subs.erase(it);
        } else {
            ++it;
        }
    }
    for (auto it = g_sidecar_subs.begin(); it != g_sidecar_subs.end();) {
        if (it->owner == owner) {
            if (it->cb) {
                it->cb->removed.store(true, std::memory_order_release);
                dropped.sidecar_subs.push_back(std::move(it->cb));
            }
            it = g_sidecar_subs.erase(it);
        } else {
            ++it;
        }
    }
    g_hotkey_count.store((uint32_t)g_hotkeys.size(), std::memory_order_release);
    remove_upe_audits_for_mod_locked(owner);
    if (ModRecord* rec = find_mod_by_handle_locked(owner)) {
        g_world_objects.clear_mod(rec->id_hash);
        g_sidecars.remove_mod(rec->id_hash);
        remove_sidecar_index_for_mod_locked(rec->id_hash);
        if (g_local_puppet_ext.has_value && g_local_puppet_ext.mod_id_hash == rec->id_hash) {
            const bool was_non_zero = g_local_puppet_ext.last_sent_non_zero ||
                                      g_local_puppet_ext.custom_flags != 0u ||
                                      g_local_puppet_ext.f[0] != 0.f ||
                                      g_local_puppet_ext.f[1] != 0.f ||
                                      g_local_puppet_ext.f[2] != 0.f;
            uint32_t next_seq = g_local_puppet_ext.seq + 1u;
            if (next_seq == 0u)
                next_seq = 1u;
            dropped.pext_reset.clear_local = true;
            dropped.pext_reset.send_zero_reliable = was_non_zero;
            dropped.pext_reset.mod_id_hash = rec->id_hash;
            dropped.pext_reset.seq = next_seq;
            g_local_puppet_ext = {};
            g_local_puppet_ext.seq = next_seq;
        }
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
            {
                std::lock_guard<std::mutex> lk(g_mu);
                cleanup_mod_resources_locked(handle, dropped);
            }
            apply_puppet_ext_reset(dropped.pext_reset);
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
            {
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
            apply_puppet_ext_reset(dropped.pext_reset);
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
    apply_puppet_ext_reset(dropped.pext_reset);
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
    // P1-16: Expose metadata-only ModInfo.xml / external records as SC_MOD_KIND_EXTERNAL_LOADER
    // so they never trigger CompatHub Native-First Auto-Yield.
    out->kind = (uint32_t)effective_query_mod_kind(rec.manifest.kind, rec.is_external_info);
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
    if (is_claim_query(mod_id)) {
        std::string want_claim;
        if (!parse_claim_query(mod_id, want_claim))
            return SC_ERR_INVALID_ARG;
        std::lock_guard<std::mutex> lk(g_mu);
        for (const auto& rec : g_mods) {
            if (!rec || !rec->loaded)
                continue;
            if (rec->manifest.kind != ModKind::SdkDll &&
                rec->manifest.kind != ModKind::ModApiBridge &&
                rec->manifest.kind != ModKind::Hybrid)
                continue;
            if (rec->is_external_info || rec->is_package_entry)
                continue;
            if (rec->manifest.id == "sporecoop.compathub")
                continue;
            for (const auto& cl : rec->manifest.claims) {
                if (claim_equals_ci(cl, want_claim)) {
                    fill_query_info(*rec, out_info);
                    return SC_OK;
                }
            }
        }
        return SC_ERR_NOT_FOUND;
    }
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

MismatchPolicy effective_policy_locked()
{
    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    return effective_mismatch_policy(in_sess, is_host, g_policy, g_host_policy);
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
        out_info->mismatch_policy = (uint32_t)effective_policy_locked();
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
            if (!g_store_cache.can_save_to(st->world)) {
                if (had_old)
                    map[key] = std::move(old_val);
                else
                    map.erase(key);
                return SC_ERR_INTERNAL;
            }
            std::string feat = store_feature_name(mod->manifest.id);
            if (feat.empty()) {
                if (had_old)
                    map[key] = std::move(old_val);
                else
                    map.erase(key);
                return SC_ERR_INVALID_ARG;
            }
            auto ps = st->put_world_checked(feat, 1, std::move(blob));
            if (ps == pstore::Store::PutStatus::Invalid || ps == pstore::Store::PutStatus::TooLarge) {
                if (had_old)
                    map[key] = std::move(old_val);
                else
                    map.erase(key);
                return ps == pstore::Store::PutStatus::TooLarge ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;
            }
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
    if (!player_key || !*player_key || !pstore::key_ok(player_key) || !key || !*key || strlen(key) > 128u)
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
    hydrate_store_from_disk_locked(false);
    auto& map = g_player_store_cache[mod->manifest.id][player_key];
    auto prev = map.find(key);
    std::vector<uint8_t> old_val;
    bool had_old = (prev != map.end());
    if (had_old)
        old_val = prev->second;
    map[key] = bytes;

    auto rollback_cache = [&]() {
        if (had_old)
            map[key] = std::move(old_val);
        else
            map.erase(key);
    };

    std::vector<uint8_t> blob;
    if (!encode_kv_blob(map, blob)) {
        rollback_cache();
        return SC_ERR_TOO_LARGE;
    }
    if (pstore::Store* st = store::world()) {
        if (!g_store_cache.can_save_to(st->world)) {
            rollback_cache();
            return SC_ERR_INTERNAL;
        }
        std::string feat = store_feature_name(mod->manifest.id);
        if (feat.empty()) {
            rollback_cache();
            return SC_ERR_INVALID_ARG;
        }
        auto ps = st->put_checked(player_key, st->name_of(player_key), feat, 1, std::move(blob), store::now_unix());
        if (ps == pstore::Store::PutStatus::Invalid || ps == pstore::Store::PutStatus::TooLarge) {
            rollback_cache();
            return ps == pstore::Store::PutStatus::TooLarge ? SC_ERR_TOO_LARGE : SC_ERR_INVALID_ARG;
        }
    } else if (store::unreadable()) {
        rollback_cache();
        return SC_ERR_INTERNAL;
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

// ---- Domain 10: SDK v1.1 (Blobs, World Files, Puppet Ext, World Objects, Sidecars & D3D9) ----

int32_t SC_CDECL api_blob_publish(ScModHandle self, const uint8_t* bytes, uint32_t len, uint32_t flags,
                                  uint64_t* out_hash64)
{
    if (!out_hash64 || !bytes || len == 0u)
        return SC_ERR_INVALID_ARG;
    if (len > SC_BLOB_MAX_BYTES)
        return SC_ERR_TOO_LARGE;
    uint32_t mod_hash = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
    }

    const uint64_t h = content_hash64(bytes, len);
    blob_cache_put(h, bytes, len);
    *out_hash64 = h;

    if (g_ctx.sess && g_ctx.sess->connected()) {
        wire::mods::ModBlobMsg msg;
        msg.subkind = wire::mods::BLOB_ANNOUNCE;
        msg.flags = (uint8_t)((flags & wire::mods::BF_VALID_MASK) | wire::mods::BF_BROADCAST);
        msg.sender_peer = g_ctx.sess->my_id();
        msg.target_peer = 0u;
        msg.mod_id_hash = mod_hash;
        msg.blob_hash64 = h;
        msg.total_size = len;
        msg.chunk_index = 0u;
        msg.chunk_count = (uint16_t)((len + wire::mods::kMaxBlobChunkBytes - 1u) / wire::mods::kMaxBlobChunkBytes);
        if (msg.valid_for_send()) {
            if (g_ctx.sess->role() == net::Role::Host) {
                broadcast_v11_blob_from_host(msg, -1);
            } else if (peer_supports_mods_v11(0u)) {
                net::Writer w;
                msg.write(w);
                g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_BLOB, w);
            }
        }
    }
    return SC_OK;
}

int32_t SC_CDECL api_blob_request(ScModHandle self, uint32_t peer_id, uint64_t blob_hash64,
                                  ScBlobCallbackFn cb, void* user, ScDestroyFn destroy)
{
    if (!cb || blob_hash64 == 0ull)
        return SC_ERR_INVALID_ARG;
    if (peer_id != SC_PEER_INVALID && peer_id >= SC_MAX_PLAYERS)
        return SC_ERR_INVALID_ARG;

    uint32_t mod_hash = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
    }

    // Fast path: already cached locally (memory LRU or verified disk cache).
    // Invoke outside all locks and destroy user exactly once via CallbackBox.
    if (auto local_data = blob_cache_load_shared(blob_hash64)) {
        auto box = std::make_shared<CallbackBox<ScBlobCallbackFn>>(cb, user, destroy);
        box->fn(box->user, blob_hash64, SC_BLOB_OK, (uint32_t)local_data->size(), (uint32_t)local_data->size(),
                local_data->empty() ? nullptr : local_data->data());
        return SC_OK;
    }

    if (!g_ctx.sess || !g_ctx.sess->connected())
        return SC_ERR_NOT_IN_SESSION;

    const uint8_t my_id = g_ctx.sess->my_id();
    const bool is_host = (g_ctx.sess->role() == net::Role::Host);
    uint8_t target = (peer_id == SC_PEER_INVALID) ? 0u : (uint8_t)peer_id;
    if (peer_id == SC_PEER_INVALID) {
        std::lock_guard<std::mutex> lk(g_mu);
        auto ait = g_blob_advertised.find({mod_hash, blob_hash64});
        if (ait != g_blob_advertised.end()) {
            for (uint8_t p : ait->second) {
                if (p != my_id) {
                    target = p;
                    break;
                }
            }
        }
    }
    if (target == my_id)
        return SC_ERR_NOT_FOUND;

    const uint8_t wire_peer = is_host ? target : 0u;
    if (!peer_supports_mods_v11(wire_peer))
        return SC_ERR_UNSUPPORTED;

    const double now = g_H ? g_H->time_seconds() : 0.0;
    auto box = std::make_shared<CallbackBox<ScBlobCallbackFn>>(cb, user, destroy);
    uint64_t req_id = 0ull;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (g_pending_blob_reqs.size() >= kMaxPendingBlobReqs) {
            box->destroy = nullptr; // caller retains ownership on error return
            return SC_ERR_LIMIT_REACHED;
        }
        size_t mod_cnt = 0;
        for (const auto& r : g_pending_blob_reqs)
            if (r.owner == self)
                mod_cnt++;
        if (mod_cnt >= kMaxPendingBlobReqsPerMod) {
            box->destroy = nullptr;
            return SC_ERR_LIMIT_REACHED;
        }
        req_id = g_next_blob_req_id++;
        PendingBlobReq req;
        req.req_id = req_id;
        req.owner = self;
        req.mod_id_hash = mod_hash;
        req.blob_hash64 = blob_hash64;
        req.requested_peer = target;
        req.last_activity = now;
        req.cb = box;
        g_pending_blob_reqs.push_back(std::move(req));
    }

    wire::mods::ModBlobMsg msg;
    msg.subkind = wire::mods::BLOB_REQUEST;
    msg.flags = wire::mods::BF_NONE;
    msg.sender_peer = my_id;
    msg.target_peer = target;
    msg.mod_id_hash = mod_hash;
    msg.blob_hash64 = blob_hash64;
    net::Writer w;
    msg.write(w);
    if (!g_ctx.sess->send_reliable_to(wire_peer, net::MSG_MOD_BLOB, w)) {
        bool erased = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end(); ++it) {
                if (it->req_id == req_id) {
                    if (it->cb)
                        it->cb->destroy = nullptr; // caller retains ownership on error return
                    g_pending_blob_reqs.erase(it);
                    erased = true;
                    break;
                }
            }
        }
        return erased ? SC_ERR_NOT_FOUND : SC_OK;
    }
    return SC_OK;
}

uint8_t SC_CDECL api_blob_has(ScModHandle self, uint64_t blob_hash64)
{
    if (blob_hash64 == 0ull)
        return 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return 0u;
    }
    return blob_cache_has(blob_hash64) ? 1u : 0u;
}

int32_t SC_CDECL api_blob_read(ScModHandle self, uint64_t blob_hash64, uint8_t* out_buf, uint32_t cap,
                               uint32_t* out_len)
{
    if (blob_hash64 == 0ull)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    auto data = blob_cache_load_shared(blob_hash64);
    if (!data)
        return SC_ERR_NOT_FOUND;
    if (out_len)
        *out_len = (uint32_t)data->size();
    if (cap < data->size())
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!data->empty()) {
        if (!out_buf)
            return SC_ERR_INVALID_ARG;
        memcpy(out_buf, data->data(), data->size());
    }
    return SC_OK;
}

int32_t SC_CDECL api_world_file_put(ScModHandle self, const char* key, const uint8_t* bytes, uint32_t len)
{
    if (!key || !*key || !is_safe_world_file_key(key))
        return SC_ERR_INVALID_ARG;
    if (len > SC_WORLD_FILE_MAX_BYTES)
        return SC_ERR_TOO_LARGE;
    if (len > 0u && !bytes)
        return SC_ERR_INVALID_ARG;

    std::string mod_id;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_id = mod->manifest.id;
    }

    std::wstring dir = world_files_mod_dir_w(mod_id, true);
    if (dir.empty())
        return SC_ERR_INTERNAL;
    const std::wstring target_name = widen_utf8(key) + L".bin";
    const std::wstring target_lo = to_lower_w(target_name);

    // Enforce per-mod per-world quota (SC_WORLD_FILE_MAX_MOD_BYTES = 32 MiB).
    uint64_t other_bytes = 0ull;
    WIN32_FIND_DATAW fd{};
    HANDLE fh = FindFirstFileW((dir + L"\\*.bin").c_str(), &fd);
    if (fh != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            if (to_lower_w(fd.cFileName) == target_lo)
                continue;
            other_bytes += ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    }
    if (other_bytes + (uint64_t)len > (uint64_t)SC_WORLD_FILE_MAX_MOD_BYTES)
        return SC_ERR_LIMIT_REACHED;

    const std::wstring full = dir + L"\\" + target_name;
    return write_file_atomic(full, bytes, len) ? SC_OK : SC_ERR_INTERNAL;
}

int32_t SC_CDECL api_world_file_get(ScModHandle self, const char* key, uint8_t* out_buf, uint32_t cap,
                                    uint32_t* out_len)
{
    if (!key || !*key || !is_safe_world_file_key(key))
        return SC_ERR_INVALID_ARG;
    std::string mod_id;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_id = mod->manifest.id;
    }

    std::wstring dir = world_files_mod_dir_w(mod_id, false);
    if (dir.empty())
        return SC_ERR_NOT_FOUND;
    const std::wstring full = dir + L"\\" + widen_utf8(key) + L".bin";
    std::vector<uint8_t> data;
    bool not_found = false;
    if (!read_file_exact_bytes(full, SC_WORLD_FILE_MAX_BYTES, data, not_found))
        return not_found ? SC_ERR_NOT_FOUND : SC_ERR_INTERNAL;
    if (out_len)
        *out_len = (uint32_t)data.size();
    if (cap < data.size())
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!data.empty()) {
        if (!out_buf)
            return SC_ERR_INVALID_ARG;
        memcpy(out_buf, data.data(), data.size());
    }
    return SC_OK;
}

int32_t SC_CDECL api_world_file_delete(ScModHandle self, const char* key)
{
    if (!key || !*key || !is_safe_world_file_key(key))
        return SC_ERR_INVALID_ARG;
    std::string mod_id;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_id = mod->manifest.id;
    }

    std::wstring dir = world_files_mod_dir_w(mod_id, false);
    if (dir.empty())
        return SC_ERR_NOT_FOUND;
    const std::wstring full = dir + L"\\" + widen_utf8(key) + L".bin";
    if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES)
        return SC_ERR_NOT_FOUND;
    return DeleteFileW(full.c_str()) ? SC_OK : SC_ERR_INTERNAL;
}

int32_t SC_CDECL api_puppet_set_local_ext(ScModHandle self, uint32_t custom_flags, float f0, float f1, float f2)
{
    if (!std::isfinite(f0) || !std::isfinite(f1) || !std::isfinite(f2))
        return SC_ERR_INVALID_ARG;

    uint32_t seq = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        g_local_puppet_ext.seq++;
        if (g_local_puppet_ext.seq == 0u)
            g_local_puppet_ext.seq = 1u;
        g_local_puppet_ext.has_value = true;
        g_local_puppet_ext.dirty = true;
        g_local_puppet_ext.mod_id_hash = mod->id_hash;
        g_local_puppet_ext.custom_flags = custom_flags;
        g_local_puppet_ext.f[0] = f0;
        g_local_puppet_ext.f[1] = f1;
        g_local_puppet_ext.f[2] = f2;
        seq = g_local_puppet_ext.seq;
    }

    const uint32_t local_pid =
        (g_ctx.sess && g_ctx.sess->connected()) ? static_cast<uint32_t>(g_ctx.sess->my_id()) : 0u;
    ScPuppetExtState st{};
    st.struct_size = (uint32_t)sizeof(ScPuppetExtState);
    st.peer_id = local_pid;
    st.custom_flags = custom_flags;
    st.seq = seq;
    st.ext_f[0] = f0;
    st.ext_f[1] = f1;
    st.ext_f[2] = f2;
    st.valid = 1u;
    modsdk_hooks::set_peer_puppet_ext(local_pid, st);
    return SC_OK;
}

int32_t SC_CDECL api_puppet_get_peer_ext(ScModHandle self, uint32_t peer_id, ScPuppetExtState* out_ext)
{
    if (!out_ext || out_ext->struct_size < sizeof(ScPuppetExtState) || peer_id >= 8u)
        return SC_ERR_INVALID_ARG;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!find_mod_by_handle_locked(self))
            return SC_ERR_NOT_FOUND;
    }
    const uint32_t sz = std::min<uint32_t>(out_ext->struct_size, (uint32_t)sizeof(ScPuppetExtState));
    ScPuppetExtState tmp{};
    if (!modsdk_hooks::get_peer_puppet_ext(peer_id, &tmp)) {
        memset(out_ext, 0, sizeof(ScPuppetExtState));
        out_ext->struct_size = sz;
        out_ext->peer_id = peer_id;
        return SC_ERR_NOT_FOUND;
    }
    *out_ext = tmp;
    out_ext->struct_size = sz;
    return SC_OK;
}

int32_t SC_CDECL api_world_obj_upsert(ScModHandle self, const ScWorldObjectState* state,
                                      const uint8_t* custom_data, uint32_t custom_len)
{
    if (!state || state->struct_size < sizeof(ScWorldObjectState))
        return SC_ERR_INVALID_ARG;
    if (state->obj_id == 0ull)
        return SC_ERR_INVALID_ARG;
    if (custom_len > SC_WOBJ_MAX_CUSTOM_BYTES)
        return SC_ERR_TOO_LARGE;
    if (custom_len > 0u && !custom_data)
        return SC_ERR_INVALID_ARG;
    for (int i = 0; i < 3; i++)
        if (!std::isfinite(state->pos[i]))
            return SC_ERR_INVALID_ARG;
    for (int i = 0; i < 4; i++)
        if (!std::isfinite(state->quat[i]))
            return SC_ERR_INVALID_ARG;
    if (!std::isfinite(state->scale) || state->scale < 0.f)
        return SC_ERR_INVALID_ARG;

    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    const bool is_guest = in_sess && g_ctx.sess->role() == net::Role::Client;

    uint32_t mod_hash = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
    }

    WorldObjectRecord rec;
    rec.mod_id_hash = mod_hash;
    rec.object_id = state->obj_id;
    rec.owner_peer = in_sess ? g_ctx.sess->my_id() : 0u;
    rec.flags = state->flags;
    rec.planet_id = state->planet_id;
    rec.type_id = state->type_id;
    rec.model_instance = state->model_instance;
    rec.model_type = state->stage_mode;
    rec.model_group = state->model_group;
    for (int i = 0; i < 3; i++)
        rec.pos[i] = state->pos[i];
    for (int i = 0; i < 4; i++)
        rec.rot[i] = state->quat[i];
    rec.scale = state->scale;
    if (custom_len > 0u)
        rec.custom_data.assign(custom_data, custom_data + custom_len);

    if (is_guest) {
        if (!peer_supports_mods_v11(0u))
            return SC_ERR_UNSUPPORTED;
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_OBJECT_OP;
        msg.mod_id_hash = mod_hash;
        msg.target_net_id = (uint32_t)(rec.object_id & 0xFFFFFFFFull);
        msg.key = "wobj";
        msg.value = rec.to_payload(wire::mods::OBJ_OP_SPAWN).encode();
        if (!msg.valid_for_send())
            return SC_ERR_INVALID_ARG;
        net::Writer w;
        msg.write(w);
        return g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, w) ? SC_OK : SC_ERR_NOT_IN_SESSION;
    }

    // Host or Solo: apply authoritatively to WorldObjectStore, broadcast if Host, and notify local subscribers.
    bool existed = false;
    std::vector<std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>> subs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        WorldObjectRecord prev;
        existed = g_world_objects.get(mod_hash, rec.object_id, prev);
        rec.revision = existed ? (prev.revision + 1u) : 1u;
        if (!g_world_objects.upsert(rec))
            return SC_ERR_LIMIT_REACHED;
        for (const auto& s : g_wobj_subs) {
            if (s.mod_id_hash == mod_hash && s.cb && s.cb->fn)
                subs.push_back(s.cb);
        }
    }

    if (is_host) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_OBJECT_OP;
        msg.mod_id_hash = mod_hash;
        msg.target_net_id = (uint32_t)(rec.object_id & 0xFFFFFFFFull);
        msg.key = "wobj";
        msg.seq = rec.revision;
        msg.value = rec.to_payload(existed ? wire::mods::OBJ_OP_UPDATE : wire::mods::OBJ_OP_SPAWN).encode();
        broadcast_v11_sync_from_host(msg, -1, false);
    }

    const ScWorldObjectState sc_st = wobj_record_to_sc(rec);
    const uint32_t ev_kind = existed ? SC_WOBJ_UPDATE : SC_WOBJ_SPAWN;
    for (const auto& cb : subs) {
        if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
            cb->fn(cb->user, ev_kind, &sc_st, rec.custom_data.empty() ? nullptr : rec.custom_data.data(),
                   (uint32_t)rec.custom_data.size());
    }
    return SC_OK;
}

int32_t SC_CDECL api_world_obj_remove(ScModHandle self, uint64_t obj_id)
{
    if (obj_id == 0ull)
        return SC_ERR_INVALID_ARG;

    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    const bool is_guest = in_sess && g_ctx.sess->role() == net::Role::Client;

    uint32_t mod_hash = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        mod_hash = mod->id_hash;
    }

    if (is_guest) {
        if (!peer_supports_mods_v11(0u))
            return SC_ERR_UNSUPPORTED;
        const uint8_t my_id = g_ctx.sess->my_id();
        {
            std::lock_guard<std::mutex> lk(g_mu);
            WorldObjectRecord existing;
            if (g_world_objects.get(mod_hash, obj_id, existing) && existing.owner_peer != my_id)
                return SC_ERR_PERMISSION;
        }
        wire::mods::WorldObjectPayload p;
        p.op = wire::mods::OBJ_OP_REMOVE;
        p.owner_peer = my_id;
        p.object_id = obj_id;
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_OBJECT_OP;
        msg.mod_id_hash = mod_hash;
        msg.target_net_id = (uint32_t)(obj_id & 0xFFFFFFFFull);
        msg.key = "wobj";
        msg.value = p.encode();
        net::Writer w;
        msg.write(w);
        return g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, w) ? SC_OK : SC_ERR_NOT_IN_SESSION;
    }

    WorldObjectRecord prev;
    std::vector<std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>> subs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_world_objects.get(mod_hash, obj_id, prev))
            return SC_ERR_NOT_FOUND;
        g_world_objects.remove(mod_hash, obj_id);
        for (const auto& s : g_wobj_subs) {
            if (s.mod_id_hash == mod_hash && s.cb && s.cb->fn)
                subs.push_back(s.cb);
        }
    }

    if (is_host) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_OBJECT_OP;
        msg.mod_id_hash = mod_hash;
        msg.target_net_id = (uint32_t)(prev.object_id & 0xFFFFFFFFull);
        msg.key = "wobj";
        msg.seq = prev.revision + 1u;
        msg.value = prev.to_payload(wire::mods::OBJ_OP_REMOVE).encode();
        broadcast_v11_sync_from_host(msg, -1, false);
    }

    ScWorldObjectState sc_st = wobj_record_to_sc(prev);
    sc_st.custom_len = 0u;
    for (const auto& cb : subs) {
        if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
            cb->fn(cb->user, SC_WOBJ_REMOVE, &sc_st, nullptr, 0u);
    }
    return SC_OK;
}

int32_t SC_CDECL api_world_obj_get(ScModHandle self, uint64_t obj_id, ScWorldObjectState* out_state,
                                   uint8_t* out_custom, uint32_t custom_cap, uint32_t* out_custom_len)
{
    if (obj_id == 0ull)
        return SC_ERR_INVALID_ARG;
    if (out_state && out_state->struct_size < sizeof(ScWorldObjectState))
        return SC_ERR_INVALID_ARG;

    WorldObjectRecord rec;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        if (!g_world_objects.get(mod->id_hash, obj_id, rec))
            return SC_ERR_NOT_FOUND;
    }

    if (out_state) {
        const uint32_t sz = std::min<uint32_t>(out_state->struct_size, (uint32_t)sizeof(ScWorldObjectState));
        *out_state = wobj_record_to_sc(rec);
        out_state->struct_size = sz;
    }
    if (out_custom_len)
        *out_custom_len = (uint32_t)rec.custom_data.size();
    if (custom_cap < rec.custom_data.size())
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!rec.custom_data.empty()) {
        if (!out_custom)
            return SC_ERR_INVALID_ARG;
        memcpy(out_custom, rec.custom_data.data(), rec.custom_data.size());
    }
    return SC_OK;
}

int32_t SC_CDECL api_world_obj_list(ScModHandle self, uint32_t planet_id, uint64_t* out_ids, uint32_t cap,
                                    uint32_t* out_count)
{
    if (!out_count)
        return SC_ERR_INVALID_ARG;
    std::vector<WorldObjectRecord> recs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        recs = (planet_id == 0u) ? g_world_objects.snapshot_all(mod->id_hash)
                                 : g_world_objects.list_by_planet(planet_id, mod->id_hash);
    }
    *out_count = (uint32_t)recs.size();
    if (cap < recs.size())
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!recs.empty()) {
        if (!out_ids)
            return SC_ERR_INVALID_ARG;
        for (size_t i = 0; i < recs.size(); i++)
            out_ids[i] = (uint64_t)recs[i].object_id;
    }
    return SC_OK;
}

uint64_t SC_CDECL api_world_obj_subscribe(ScModHandle self, ScWorldObjCallbackFn cb, void* user,
                                          ScDestroyFn destroy)
{
    if (!cb)
        return SC_WOBJ_SUB_INVALID;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_WOBJ_SUB_INVALID;
    WorldObjSub s;
    s.handle = g_next_wobj_sub_handle++;
    s.owner = self;
    s.mod_id_hash = mod->id_hash;
    s.cb = std::make_shared<CallbackBox<ScWorldObjCallbackFn>>(cb, user, destroy);
    const uint64_t h = s.handle;
    g_wobj_subs.push_back(std::move(s));
    return h;
}

int32_t SC_CDECL api_world_obj_unsubscribe(ScModHandle self, uint64_t sub_handle)
{
    if (sub_handle == SC_WOBJ_SUB_INVALID)
        return SC_ERR_INVALID_ARG;
    std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_wobj_subs.begin(); it != g_wobj_subs.end(); ++it) {
            if (it->handle == sub_handle && (self == SC_MOD_HANDLE_INVALID || it->owner == self)) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_wobj_subs.erase(it);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

int32_t SC_CDECL api_creation_sidecar_set(ScModHandle self, const ScResourceKey* creation_key,
                                          uint64_t blob_hash64, const uint8_t* meta_bytes, uint32_t meta_len)
{
    if (!creation_key || creation_key->instance == 0u)
        return SC_ERR_INVALID_ARG;
    if (meta_len > SC_SIDECAR_MAX_META_BYTES)
        return SC_ERR_TOO_LARGE;
    if (meta_len > 0u && !meta_bytes)
        return SC_ERR_INVALID_ARG;

    const bool is_remove = (blob_hash64 == 0ull && meta_len == 0u);
    uint32_t blob_sz = 0u;
    if (blob_hash64 != 0ull)
        blob_cache_has(blob_hash64, &blob_sz);

    const bool in_sess = g_ctx.sess && g_ctx.sess->connected();
    const bool is_host = in_sess && g_ctx.sess->role() == net::Role::Host;
    const bool is_guest = in_sess && g_ctx.sess->role() == net::Role::Client;
    const uint32_t owner_peer = in_sess ? (uint32_t)g_ctx.sess->my_id() : 0u;

    if (is_guest) {
        if (!peer_supports_mods_v11(0u))
            return SC_ERR_UNSUPPORTED;
        CreationSidecarRecord rec;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            ModRecord* mod = find_mod_by_handle_locked(self);
            if (!mod)
                return SC_ERR_NOT_FOUND;
            const SidecarIndexKey idx{mod->id_hash, creation_key->instance, creation_key->group};
            auto oit = g_sidecar_owners.find(idx);
            if (oit != g_sidecar_owners.end() && oit->second != owner_peer)
                return SC_ERR_PERMISSION;
            if (is_remove && oit == g_sidecar_owners.end())
                return SC_OK;
            CreationSidecarRecord prev;
            const bool existed = g_sidecars.get(mod->id_hash, creation_key->instance, creation_key->group, prev);
            rec.mod_id_hash = mod->id_hash;
            rec.creation_instance = creation_key->instance;
            rec.creation_type = creation_key->type;
            rec.creation_group = creation_key->group;
            rec.blob_hash64 = blob_hash64;
            rec.blob_size = blob_sz;
            rec.revision = existed ? (prev.revision + 1u) : 1u;
            rec.flags = is_remove
                            ? wire::mods::SIDECAR_FLAG_REMOVE
                            : ((blob_hash64 != 0ull) ? wire::mods::SIDECAR_FLAG_HAS_BLOB
                                                     : wire::mods::SIDECAR_FLAG_NONE);
            if (!is_remove && meta_len > 0u)
                rec.metadata.assign(meta_bytes, meta_bytes + meta_len);
        }
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_CREATION_SIDECAR;
        msg.mod_id_hash = rec.mod_id_hash;
        msg.target_net_id = owner_peer;
        msg.key = "sc";
        msg.seq = rec.revision;
        msg.value = rec.to_payload().encode();
        if (!msg.valid_for_send())
            return SC_ERR_INVALID_ARG;
        net::Writer w;
        msg.write(w);
        return g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, w) ? SC_OK : SC_ERR_NOT_IN_SESSION;
    }

    // Host or Solo: apply authoritatively, broadcast if Host, and notify local subscribers.
    CreationSidecarRecord rec;
    bool did_remove = false;
    std::vector<std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>>> subs;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;

        const SidecarIndexKey idx{mod->id_hash, creation_key->instance, creation_key->group};
        CreationSidecarRecord prev;
        const bool existed = g_sidecars.get(mod->id_hash, creation_key->instance, creation_key->group, prev);
        rec.mod_id_hash = mod->id_hash;
        rec.creation_instance = creation_key->instance;
        rec.creation_type = creation_key->type;
        rec.creation_group = creation_key->group;
        rec.revision = existed ? (prev.revision + 1u) : 1u;

        if (is_remove) {
            rec.flags = wire::mods::SIDECAR_FLAG_REMOVE;
            if (existed) {
                g_sidecars.remove(rec.mod_id_hash, rec.creation_instance, rec.creation_group);
                g_sidecar_owners.erase(idx);
                auto cit = g_sidecars_by_creation.find({rec.creation_instance, rec.creation_group});
                if (cit != g_sidecars_by_creation.end()) {
                    cit->second.erase(rec.mod_id_hash);
                    if (cit->second.empty())
                        g_sidecars_by_creation.erase(cit);
                }
                did_remove = true;
            }
        } else {
            rec.blob_hash64 = blob_hash64;
            rec.blob_size = blob_sz;
            rec.flags = (blob_hash64 != 0ull) ? wire::mods::SIDECAR_FLAG_HAS_BLOB : wire::mods::SIDECAR_FLAG_NONE;
            if (meta_len > 0u)
                rec.metadata.assign(meta_bytes, meta_bytes + meta_len);

            if (!g_sidecars.set(rec))
                return SC_ERR_LIMIT_REACHED;
            g_sidecar_owners[idx] = owner_peer;
            g_sidecars_by_creation[{rec.creation_instance, rec.creation_group}].insert(rec.mod_id_hash);

            for (const auto& s : g_sidecar_subs) {
                if (s.mod_id_hash == rec.mod_id_hash && s.cb && s.cb->fn)
                    subs.push_back(s.cb);
            }
        }
    }

    if (!is_remove) {
        const ScCreationSidecarInfo info = sidecar_record_to_sc(rec, owner_peer);
        for (const auto& cb : subs) {
            if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                cb->fn(cb->user, &info, rec.metadata.empty() ? nullptr : rec.metadata.data(),
                       (uint32_t)rec.metadata.size());
        }
    }

    if (is_host && (!is_remove || did_remove)) {
        wire::mods::ModSyncMsg msg;
        msg.subkind = wire::mods::SYNC_CREATION_SIDECAR;
        msg.mod_id_hash = rec.mod_id_hash;
        msg.target_net_id = owner_peer;
        msg.key = "sc";
        msg.seq = rec.revision;
        msg.value = rec.to_payload().encode();
        if (msg.valid_for_send())
            broadcast_v11_sync_from_host(msg, -1, false);
    }
    return SC_OK;
}

int32_t SC_CDECL api_creation_sidecar_get(ScModHandle self, const ScResourceKey* creation_key,
                                          ScCreationSidecarInfo* out_info, uint8_t* out_meta,
                                          uint32_t meta_cap, uint32_t* out_meta_len)
{
    if (!creation_key || creation_key->instance == 0u)
        return SC_ERR_INVALID_ARG;
    if (out_info && out_info->struct_size < sizeof(ScCreationSidecarInfo))
        return SC_ERR_INVALID_ARG;

    CreationSidecarRecord rec;
    uint32_t owner_peer = 0u;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_handle_locked(self);
        if (!mod)
            return SC_ERR_NOT_FOUND;
        if (!g_sidecars.get(mod->id_hash, creation_key->instance, creation_key->group, rec))
            return SC_ERR_NOT_FOUND;
        auto oit = g_sidecar_owners.find({mod->id_hash, creation_key->instance, creation_key->group});
        if (oit != g_sidecar_owners.end())
            owner_peer = oit->second;
    }

    if (out_info) {
        const uint32_t sz = std::min<uint32_t>(out_info->struct_size, (uint32_t)sizeof(ScCreationSidecarInfo));
        *out_info = sidecar_record_to_sc(rec, owner_peer);
        out_info->struct_size = sz;
    }
    if (out_meta_len)
        *out_meta_len = (uint32_t)rec.metadata.size();
    if (meta_cap < rec.metadata.size())
        return SC_ERR_BUFFER_TOO_SMALL;
    if (!rec.metadata.empty()) {
        if (!out_meta)
            return SC_ERR_INVALID_ARG;
        memcpy(out_meta, rec.metadata.data(), rec.metadata.size());
    }
    return SC_OK;
}

uint64_t SC_CDECL api_creation_sidecar_subscribe(ScModHandle self, ScCreationSidecarCallbackFn cb, void* user,
                                                 ScDestroyFn destroy)
{
    if (!cb)
        return SC_SIDECAR_SUB_INVALID;
    std::lock_guard<std::mutex> lk(g_mu);
    ModRecord* mod = find_mod_by_handle_locked(self);
    if (!mod)
        return SC_SIDECAR_SUB_INVALID;
    SidecarSub s;
    s.handle = g_next_sidecar_sub_handle++;
    s.owner = self;
    s.mod_id_hash = mod->id_hash;
    s.cb = std::make_shared<CallbackBox<ScCreationSidecarCallbackFn>>(cb, user, destroy);
    const uint64_t h = s.handle;
    g_sidecar_subs.push_back(std::move(s));
    return h;
}

int32_t SC_CDECL api_creation_sidecar_unsubscribe(ScModHandle self, uint64_t sub_handle)
{
    if (sub_handle == SC_SIDECAR_SUB_INVALID)
        return SC_ERR_INVALID_ARG;
    std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>> dropped;
    bool found = false;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto it = g_sidecar_subs.begin(); it != g_sidecar_subs.end(); ++it) {
            if (it->handle == sub_handle && (self == SC_MOD_HANDLE_INVALID || it->owner == self)) {
                if (it->cb) {
                    it->cb->removed.store(true, std::memory_order_release);
                    dropped = std::move(it->cb);
                }
                g_sidecar_subs.erase(it);
                found = true;
                break;
            }
        }
    }
    return found ? SC_OK : SC_ERR_NOT_FOUND;
}

uint8_t SC_CDECL api_d3d_inside_overlay(void)
{
    return modsdk_hooks::is_d3d_inside_overlay() ? 1u : 0u;
}

void on_creation_transfer_observer(uint32_t direction, uint32_t peer_id, const ScResourceKey& creation_key)
{
    if (!g_initialized.load(std::memory_order_acquire) || creation_key.instance == 0u)
        return;

    struct MatchedSidecar {
        CreationSidecarRecord rec;
        uint32_t owner_peer = 0u;
        std::vector<std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>>> subs;
    };
    std::vector<MatchedSidecar> matched;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto collect_for_key = [&](uint32_t inst, uint32_t grp) {
            auto cit = g_sidecars_by_creation.find({inst, grp});
            if (cit == g_sidecars_by_creation.end())
                return;
            for (uint32_t mh : cit->second) {
                CreationSidecarRecord rec;
                if (!g_sidecars.get(mh, inst, grp, rec))
                    continue;
                uint32_t owner = 0u;
                auto oit = g_sidecar_owners.find({mh, inst, grp});
                if (oit != g_sidecar_owners.end())
                    owner = oit->second;
                MatchedSidecar ms;
                ms.rec = std::move(rec);
                ms.owner_peer = owner;
                if (direction == 1u) {
                    for (const auto& s : g_sidecar_subs) {
                        if (s.mod_id_hash == mh && s.cb && s.cb->fn)
                            ms.subs.push_back(s.cb);
                    }
                }
                matched.push_back(std::move(ms));
            }
        };
        if (creation_key.group != 0u) {
            collect_for_key(creation_key.instance, creation_key.group);
        } else {
            for (const auto& [cg, _] : g_sidecars_by_creation) {
                if (cg.first == creation_key.instance)
                    collect_for_key(cg.first, cg.second);
            }
        }
    }

    if (matched.empty())
        return;

    if (direction == 0u) {
        if (!g_ctx.sess || !g_ctx.sess->connected())
            return;
        const bool is_host = (g_ctx.sess->role() == net::Role::Host);
        const uint8_t my_id = g_ctx.sess->my_id();
        auto send_to_target = [&](const wire::mods::ModSyncMsg& sm, const wire::mods::ModBlobMsg* bm) {
            net::Writer sw;
            sm.write(sw);
            net::Writer bw;
            if (bm)
                bm->write(bw);
            if (is_host) {
                if (peer_id == 0xFFFFFFFFu || peer_id == SC_PEER_INVALID) {
                    for (const auto& p : g_ctx.sess->players()) {
                        if (p.id == 0u || !peer_supports_mods_v11(p.id))
                            continue;
                        g_ctx.sess->send_reliable_to(p.id, net::MSG_MOD_SYNC, sw);
                        if (bm)
                            g_ctx.sess->send_reliable_to(p.id, net::MSG_MOD_BLOB, bw);
                    }
                } else if (peer_id > 0u && peer_id < SC_MAX_PLAYERS && peer_supports_mods_v11((uint8_t)peer_id)) {
                    g_ctx.sess->send_reliable_to((uint8_t)peer_id, net::MSG_MOD_SYNC, sw);
                    if (bm)
                        g_ctx.sess->send_reliable_to((uint8_t)peer_id, net::MSG_MOD_BLOB, bw);
                }
            } else if (peer_supports_mods_v11(0u)) {
                g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, sw);
                if (bm)
                    g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_BLOB, bw);
            }
        };

        for (const auto& m : matched) {
            wire::mods::ModSyncMsg sm;
            sm.subkind = wire::mods::SYNC_CREATION_SIDECAR;
            sm.mod_id_hash = m.rec.mod_id_hash;
            sm.target_net_id = m.owner_peer;
            sm.key = "sc";
            sm.seq = m.rec.revision;
            sm.value = m.rec.to_payload().encode();
            if (!sm.valid_for_send())
                continue;
            wire::mods::ModBlobMsg bm;
            bool send_bm = false;
            if (m.rec.blob_hash64 != 0ull) {
                uint32_t bsz = 0u;
                if (blob_cache_has(m.rec.blob_hash64, &bsz) && bsz > 0u) {
                    bm.subkind = wire::mods::BLOB_ANNOUNCE;
                    bm.flags = wire::mods::BF_BROADCAST;
                    bm.sender_peer = my_id;
                    bm.target_peer = (peer_id < SC_MAX_PLAYERS) ? (uint8_t)peer_id : 0u;
                    bm.mod_id_hash = m.rec.mod_id_hash;
                    bm.blob_hash64 = m.rec.blob_hash64;
                    bm.total_size = bsz;
                    bm.chunk_index = 0u;
                    bm.chunk_count =
                        (uint16_t)((bsz + wire::mods::kMaxBlobChunkBytes - 1u) / wire::mods::kMaxBlobChunkBytes);
                    send_bm = bm.valid_for_send();
                }
            }
            send_to_target(sm, send_bm ? &bm : nullptr);
        }
    } else if (direction == 1u) {
        // Inbound creation received: re-notify subscribers for already-cached sidecars.
        for (const auto& m : matched) {
            const ScCreationSidecarInfo info = sidecar_record_to_sc(m.rec, m.owner_peer);
            for (const auto& cb : m.subs) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, &info, m.rec.metadata.empty() ? nullptr : m.rec.metadata.data(),
                           (uint32_t)m.rec.metadata.size());
            }
        }
    }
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
    // Domain 10 (SDK v1.1)
    api_blob_publish,
    api_blob_request,
    api_blob_has,
    api_blob_read,
    api_world_file_put,
    api_world_file_get,
    api_world_file_delete,
    api_puppet_set_local_ext,
    api_puppet_get_peer_ext,
    api_world_obj_upsert,
    api_world_obj_remove,
    api_world_obj_get,
    api_world_obj_list,
    api_world_obj_subscribe,
    api_world_obj_unsubscribe,
    api_creation_sidecar_set,
    api_creation_sidecar_get,
    api_creation_sidecar_subscribe,
    api_creation_sidecar_unsubscribe,
    api_d3d_inside_overlay,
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
                          bool in_sdk_dir, bool in_mlibs_dir, const std::set<std::string>& declared_pkg_lower,
                          std::set<std::wstring>& seen_pkg_paths, std::set<std::string>& seen_pkg_names)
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
        std::wstring canon = canonical_path_lower(full);
        if (!seen_pkg_paths.insert(canon).second)
            continue;
        if (in_mlibs_dir && !seen_pkg_names.insert(lower_fn).second)
            continue;
        FileClassifyResult cls = classify_file(fname, in_sdk_dir, in_mlibs_dir);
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
        seen_pkg_names.insert(lower_fn);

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
        // Show clean .package filenames directly for CustomPackage (distinguishing multi-file packs like
        // SporeEat_Parts.package / SporeEat_Water.package), and clean DLC labels without redundant filename suffix.
        if (cls.cls == FileClassification::CustomPackage || cls.label.empty())
            rec->manifest.name = fname;
        else
            rec->manifest.name = cls.label;
        // REA-B-01: keep "1.0.0" in wire manifest so Strict required_set_hash stays 100% compatible with 0.8.18;
        // synthetic "1.0.0" display is suppressed strictly inside ui_snapshot().
        rec->manifest.version = "1.0.0";
        rec->manifest.kind = ModKind::Package;
        rec->manifest.tier = eff_tier;
        rec->manifest.description =
            std::string(in_mlibs_dir ? "ModAPI mLibs DBPF package (" : "DBPF package (") + std::to_string(rcnt) +
            " records)";
        rec->id_hash = mod_id_hash(id);
        rec->is_package_entry = true;
        rec->is_managed_pkg = in_sdk_dir;
        rec->enabled = enabled;
        if (in_sdk_dir) {
            rec->pkg_files_w.push_back(full);
            rec->loaded = g_mounted_mod_dbs.count(to_lower_w(full)) > 0;
            rec->restart_needed = (!rec->enabled && rec->loaded);
        } else {
            // Packages in Data/, DataEP1/, mLibs/, and AppData\Spore are already mounted natively.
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
    rec->manifest.version = (version == "installed" || version == "loaded" || version == "external") ? std::string() : version;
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
                } else if (lo == "sporemodapi.dll" || lo.rfind("sporemodapi-", 0) == 0 ||
                           lo.rfind("sporemodapi.", 0) == 0 || lo == "sporemodloader.dll") {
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

void load_sdk_dlls_in_order(const std::vector<std::string>& order, bool deferred_pass)
{
    std::wstring sdir = shadow_dir_w();
    if (!sdir.empty())
        CreateDirectoryW(sdir.c_str(), nullptr);
    int inst = g_H ? g_H->instance_id() : 1;

    for (const auto& mid : order) {
        std::wstring src_dll;
        ScModHandle handle = SC_MOD_HANDLE_INVALID;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            ModRecord* rec = find_mod_by_id_locked(mid);
            if (!rec || !rec->from_disk || !rec->enabled || rec->loaded || rec->has_conflict)
                continue;
            if (rec->manifest.kind != ModKind::SdkDll && rec->manifest.kind != ModKind::Hybrid)
                continue;
            if (deferred_pass && !rec->deferred_for_pkg_deps)
                continue;

            // P1-5: Verify every required (non-optional) dependency actually loaded & activated.
            // Propagate failed-dependency status transitively and defer consumers whose required
            // managed package mounts are still pending.
            auto dep_states = build_dep_activation_states_locked();
            DepCheckResult dep_chk = check_runtime_dep_activation(rec->manifest, dep_states);
            if (!dep_chk.ready) {
                if (dep_chk.deferred_for_package && !deferred_pass) {
                    rec->deferred_for_pkg_deps = true;
                    g_pending_dll_after_pkg.store(true, std::memory_order_release);
                    continue;
                }
                rec->deferred_for_pkg_deps = false;
                rec->load_failed = true;
                rec->load_error = dep_chk.reason.empty() ? "Required dependency failed to activate" : dep_chk.reason;
                rec->has_conflict = true;
                rec->conflict_reason = rec->load_error;
                if (g_H && g_M)
                    g_H->log(g_M, SK_WARN, "modsdk: skipping '%s': %s", rec->manifest.id.c_str(),
                             rec->load_error.c_str());
                continue;
            }
            rec->deferred_for_pkg_deps = false;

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
            apply_puppet_ext_reset(dropped.pext_reset);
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
                rec->disk_update_pending = false;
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

void scan_and_load_disk_mods(bool allow_load_dlls)
{
    std::wstring cm_dir = coop_mods_dir_w();
    std::wstring bin_dir = module_dir_of(GetModuleHandleW(nullptr));
    std::wstring game_root = parent_dir(bin_dir);

    std::set<std::string> declared_pkg_lower;
    std::map<std::string, std::string> seen_disk_ids_this_pass;
    std::map<std::string, std::vector<std::string>> dup_disk_origins;
    std::vector<ModManifest> duplicate_manifests_this_pass;

    // 1. Preserve already-loaded managed DLLs/packages and dynamic bridge mods; clear stale static entries.
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_packages.clear();
        g_mods.erase(std::remove_if(g_mods.begin(), g_mods.end(), [](const std::unique_ptr<ModRecord>& r) {
            return r->is_package_entry || r->is_external_info || (r->from_disk && !r->loaded);
        }), g_mods.end());
        // Preserve running package records of already-loaded disk mods so Rescan never replaces their
        // active hashes/paths with unmounted disk edits.
        for (const auto& m : g_mods) {
            if (m->from_disk && m->loaded) {
                for (const auto& pr : m->running_pkg_records) {
                    PackageRecord copy = pr;
                    copy.info.enabled = 1u;
                    g_packages.push_back(std::move(copy));
                }
                for (const auto& pkg_rel : m->manifest.packages) {
                    size_t sl = pkg_rel.find_last_of("/\\");
                    declared_pkg_lower.insert(
                        to_lower_ascii(sl == std::string::npos ? pkg_rel : pkg_rel.substr(sl + 1)));
                }
            }
        }
    }

    auto make_unique_diag_id_locked = [](const std::string& pfx, const std::string& folder_name) -> std::string {
        std::string base = pfx + sanitize_id_part(folder_name, 26);
        if (!find_mod_by_id_locked(base))
            return base;
        for (int idx = 2; idx < 100; idx++) {
            std::string cand = base + "." + std::to_string(idx);
            if (cand.size() > 36)
                cand.resize(36);
            if (!find_mod_by_id_locked(cand))
                return cand;
        }
        return base;
    };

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
                std::string cur_hint = "mods\\coop_mods\\" + folder_name;
                if (!ok) {
                    std::lock_guard<std::mutex> lk(g_mu);
                    std::string err_id = make_unique_diag_id_locked("err.", folder_name);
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
                    rec->path_hint = cur_hint + "\\mod.json";
                    g_mods.push_back(std::move(rec));
                    continue;
                }

                // P1-4: Detect duplicate IDs across two distinct directories within the same discovery pass
                // separately from previously loaded records. Never combine or overwrite their state.
                if (auto sit = seen_disk_ids_this_pass.find(mf.id); sit != seen_disk_ids_this_pass.end()) {
                    duplicate_manifests_this_pass.push_back(mf);
                    dup_disk_origins[mf.id].push_back(cur_hint);
                    std::lock_guard<std::mutex> lk(g_mu);
                    std::string dup_id = make_unique_diag_id_locked("dup.", folder_name);
                    auto rec = std::make_unique<ModRecord>();
                    rec->manifest.id = dup_id;
                    rec->manifest.name = mf.name + " (duplicate id: " + mf.id + ")";
                    rec->manifest.version = mf.version;
                    rec->manifest.kind = mf.kind;
                    rec->manifest.tier = mf.tier;
                    rec->id_hash = mod_id_hash(dup_id);
                    rec->dir_w = sub_dir;
                    rec->from_disk = true;
                    rec->enabled = false;
                    rec->loaded = false;
                    rec->toggleable = false;
                    rec->has_conflict = true;
                    rec->conflict_reason =
                        "Duplicate mod id '" + mf.id + "' (also in " + sit->second + ")";
                    rec->path_hint = cur_hint;
                    g_mods.push_back(std::move(rec));
                    continue;
                }
                seen_disk_ids_this_pass[mf.id] = cur_hint;

                uint64_t content_h = 0;
                uint64_t asset_h = 0;
                std::vector<std::wstring> pkg_paths_w;
                std::vector<PackageRecord> pkg_records;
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
                        pkg_records.push_back(std::move(pr));
                    }
                }
                if (content_h == 0)
                    content_h = fnv1a_64_str(mf.id + "@" + mf.version);

                std::lock_guard<std::mutex> lk(g_mu);
                if (ModRecord* existing = find_mod_by_id_locked(mf.id)) {
                    if (existing->is_bridge) {
                        std::string dup_id = make_unique_diag_id_locked("dup.", folder_name);
                        auto rec = std::make_unique<ModRecord>();
                        rec->manifest.id = dup_id;
                        rec->manifest.name = mf.name + " (duplicate id: " + mf.id + ")";
                        rec->manifest.version = mf.version;
                        rec->manifest.kind = mf.kind;
                        rec->manifest.tier = mf.tier;
                        rec->id_hash = mod_id_hash(dup_id);
                        rec->dir_w = sub_dir;
                        rec->from_disk = true;
                        rec->enabled = false;
                        rec->loaded = false;
                        rec->toggleable = false;
                        rec->has_conflict = true;
                        rec->conflict_reason = "Duplicate mod id '" + mf.id + "' (already active via ModAPI Bridge)";
                        rec->path_hint = cur_hint;
                        g_mods.push_back(std::move(rec));
                        continue;
                    }
                    // P0-4: Already loaded (on Rescan): preserve the running generation's hashes, manifest,
                    // and package paths. Record any disk change as pending restart without mutating advertised hashes.
                    bool pkg_changed = (pkg_paths_w.size() != existing->pkg_files_w.size());
                    if (!pkg_changed) {
                        for (size_t pi = 0; pi < pkg_paths_w.size(); pi++) {
                            if (canonical_path_lower(pkg_paths_w[pi]) != canonical_path_lower(existing->pkg_files_w[pi])) {
                                pkg_changed = true;
                                break;
                            }
                        }
                    }
                    const bool changed = (content_h != existing->content_hash64) ||
                                         (asset_h != existing->asset_hash64) ||
                                         (mf.version != existing->manifest.version) ||
                                         (mf.kind != existing->manifest.kind) ||
                                         (mf.tier != existing->manifest.tier) ||
                                         (canonical_path_lower(sub_dir) != canonical_path_lower(existing->dir_w)) ||
                                         pkg_changed;
                    existing->disk_update_pending = changed;
                    if (changed) {
                        existing->pending_content_hash64 = content_h;
                        existing->pending_asset_hash64 = asset_h;
                        existing->pending_version = mf.version;
                        existing->restart_needed = true;
                    } else {
                        existing->pending_content_hash64 = 0;
                        existing->pending_asset_hash64 = 0;
                        existing->pending_version.clear();
                        existing->restart_needed = (existing->enabled != existing->loaded);
                    }
                    continue;
                }

                const bool is_enabled = g_disabled_ids.count(mf.id) == 0;
                for (auto& pr : pkg_records) {
                    pr.info.enabled = is_enabled ? 1u : 0u;
                    g_packages.push_back(pr);
                }

                auto rec = std::make_unique<ModRecord>();
                rec->manifest = std::move(mf);
                rec->id_hash = mod_id_hash(rec->manifest.id);
                rec->dir_w = sub_dir;
                if (!rec->manifest.entry.empty() && is_safe_rel_path(rec->manifest.entry, ".dll"))
                    rec->src_dll_w = sub_dir + L"\\" + widen_utf8(rec->manifest.entry);
                rec->pkg_files_w = std::move(pkg_paths_w);
                rec->running_pkg_records = std::move(pkg_records);
                rec->path_hint = cur_hint;
                rec->from_disk = true;
                rec->is_managed_pkg = (rec->manifest.kind == ModKind::Package);
                rec->enabled = is_enabled;
                // Managed .package mods become `loaded = true` only once actually mounted into Spore DBPF.
                if (rec->manifest.kind == ModKind::Package && rec->enabled && !rec->pkg_files_w.empty()) {
                    rec->loaded = all_mod_packages_mounted_locked(*rec);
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

    // Mark already-loaded disk mods whose folder disappeared on disk as needing restart while preserving running hashes.
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            if (m->from_disk && m->loaded && !seen_disk_ids_this_pass.count(m->manifest.id)) {
                m->disk_update_pending = true;
                m->restart_needed = true;
            }
        }
    }

    // 3. Scan loose .package files in mods/coop_mods/, Data/, DataEP1/, mLibs/, and AppData\Roaming\Spore.
    std::set<std::wstring> seen_pkg_paths;
    std::set<std::string> seen_pkg_names;
    if (!cm_dir.empty())
        scan_packages_in_dir(cm_dir, SC_PKG_SRC_MANAGED, "mods\\coop_mods\\", true, false, declared_pkg_lower,
                             seen_pkg_paths, seen_pkg_names);
    if (!game_root.empty()) {
        scan_packages_in_dir(game_root + L"\\Data", SC_PKG_SRC_DATA, "Data\\", false, false, declared_pkg_lower,
                             seen_pkg_paths, seen_pkg_names);
        scan_packages_in_dir(game_root + L"\\DataEP1", SC_PKG_SRC_DATA_EP1, "DataEP1\\", false, false,
                             declared_pkg_lower, seen_pkg_paths, seen_pkg_names);
    }
    // SDK v1.1: Discover ModAPI Launcher Kit mLibs/*.package archives across SporebinEP1 and ModAPI install paths.
    if (!bin_dir.empty())
        scan_packages_in_dir(bin_dir + L"\\mLibs", SC_PKG_SRC_MODAPI, "SporebinEP1\\mLibs\\", false, true,
                             declared_pkg_lower, seen_pkg_paths, seen_pkg_names);
    if (!game_root.empty()) {
        scan_packages_in_dir(game_root + L"\\mLibs", SC_PKG_SRC_MODAPI, "mLibs\\", false, true, declared_pkg_lower,
                             seen_pkg_paths, seen_pkg_names);
        // Only treat SporeModLoader\ModLibs\*.package as active mounted packages when SporeModLoader /
        // SporeModAPI is actually loaded in this process (prevents stale leftover packages after loader
        // uninstall from polluting Strict multiplayer manifests).
        bool sml_loaded =
            GetModuleHandleW(L"SporeModAPI.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI.combined.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI.march2017.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI.disk.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI-march2017.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI-disk.dll") != nullptr ||
            GetModuleHandleW(L"SporeModAPI-steam_patched.dll") != nullptr;
        if (!sml_loaded && !bin_dir.empty()) {
            if (HMODULE h_di = GetModuleHandleW(L"dinput8.dll")) {
                wchar_t di_path[MAX_PATH * 2] = {};
                DWORD dn = GetModuleFileNameW(h_di, di_path, (DWORD)std::size(di_path));
                if (dn > 0 && to_lower_w(std::wstring(di_path, dn)).rfind(to_lower_w(bin_dir + L"\\"), 0) == 0) {
                    WIN32_FIND_DATAW cfd{};
                    HANDLE ch = FindFirstFileW((game_root + L"\\SporeModLoader\\CoreLibs\\SporeModAPI*.dll").c_str(), &cfd);
                    if (ch != INVALID_HANDLE_VALUE) {
                        sml_loaded = true;
                        FindClose(ch);
                    }
                }
            }
        }
        if (sml_loaded) {
            scan_packages_in_dir(game_root + L"\\SporeModLoader\\ModLibs", SC_PKG_SRC_MODAPI,
                                 "SporeModLoader\\ModLibs\\", false, true, declared_pkg_lower, seen_pkg_paths,
                                 seen_pkg_names);
        }
    }
    wchar_t progdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, progdata)) && progdata[0]) {
        scan_packages_in_dir(std::wstring(progdata) + L"\\Spore ModAPI Launcher Kit\\mLibs", SC_PKG_SRC_MODAPI,
                             "ProgramData\\ModAPI\\mLibs\\", false, true, declared_pkg_lower, seen_pkg_paths,
                             seen_pkg_names);
    }
    wchar_t localdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_LOCAL_APPDATA, nullptr, 0, localdata)) && localdata[0]) {
        scan_packages_in_dir(std::wstring(localdata) + L"\\Spore ModAPI Launcher Kit\\mLibs", SC_PKG_SRC_MODAPI,
                             "LocalAppData\\ModAPI\\mLibs\\", false, true, declared_pkg_lower, seen_pkg_paths,
                             seen_pkg_names);
    }
    wchar_t appdata[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appdata)) && appdata[0]) {
        std::wstring sp = std::wstring(appdata) + L"\\Spore";
        scan_packages_in_dir(sp, SC_PKG_SRC_APPDATA, "AppData\\Spore\\", false, false, declared_pkg_lower,
                             seen_pkg_paths, seen_pkg_names);
        scan_packages_in_dir(sp + L"\\Data", SC_PKG_SRC_APPDATA, "AppData\\Spore\\Data\\", false, false,
                             declared_pkg_lower, seen_pkg_paths, seen_pkg_names);
        scan_packages_in_dir(std::wstring(appdata) + L"\\Spore ModAPI Launcher Kit\\mLibs", SC_PKG_SRC_MODAPI,
                             "AppData\\ModAPI\\mLibs\\", false, true, declared_pkg_lower, seen_pkg_paths,
                             seen_pkg_names);
    }

    // 4. Detect external loaders, ModInfo.xml, Ribosome, ModAPI, and crash hazards (RTSSHooks.dll).
    scan_external_loaders_and_hazards(bin_dir, cm_dir);

    // 5. Clear prior resolved dependency/claims conflicts (preserving real load/JSON/dup/hazard errors)
    //    so repeated Rescans never duplicate conflict text, then resolve deterministic load order.
    std::vector<ModManifest> to_resolve;
    std::set<std::string> in_resolve_ids;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        for (auto& m : g_mods) {
            const bool is_diag_rec =
                m->manifest.id.rfind("err.", 0) == 0 || m->manifest.id.rfind("dup.", 0) == 0;
            if (!m->is_hazard && !is_diag_rec) {
                m->has_conflict = m->load_failed;
                m->conflict_reason = m->load_failed ? m->load_error : std::string();
            }
            if (!is_diag_rec && (m->from_disk || m->is_bridge || m->is_managed_pkg) && (m->enabled || m->loaded)) {
                to_resolve.push_back(m->manifest);
                in_resolve_ids.insert(m->manifest.id);
            }
        }
        for (const auto& dm : duplicate_manifests_this_pass) {
            if (in_resolve_ids.count(dm.id))
                to_resolve.push_back(dm);
        }
    }
    LoadOrderResult ord = resolve_load_order(to_resolve, COOP_VERSION);
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_resolved_load_order = ord.order;
        for (const auto& iss : ord.issues) {
            if (ModRecord* m = find_mod_by_id_locked(iss.mod_id)) {
                m->has_conflict = true;
                std::string detail = iss.detail;
                if (iss.kind == LoadIssueKind::DuplicateId) {
                    auto oit = dup_disk_origins.find(iss.mod_id);
                    if (oit != dup_disk_origins.end() && !oit->second.empty()) {
                        detail += " (folders: " + m->path_hint;
                        for (const auto& oh : oit->second)
                            detail += ", " + oh;
                        detail += ")";
                    }
                    if (m->loaded)
                        m->restart_needed = true;
                }
                if (!m->conflict_reason.empty())
                    m->conflict_reason += "; ";
                m->conflict_reason += detail;
            }
            if (iss.kind == LoadIssueKind::ClaimsConflict)
                g_hook_collisions++;
        }
    }

    // 5b. Mount enabled managed .package mods via Spore DBPF in resolved load order (only outside Present;
    //     defers automatically to the first tick() outside Present() if IResourceManager is not initialized yet).
    if (allow_load_dlls) {
        if (!sk_inside_frame(g_H) && get_resource_manager() != nullptr) {
            mount_pending_managed_packages();
        } else {
            bool has_unmounted = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                for (const auto& m : g_mods) {
                    if (!m->enabled || m->has_conflict || m->load_failed || m->pkg_files_w.empty())
                        continue;
                    if (!all_mod_packages_mounted_locked(*m)) {
                        has_unmounted = true;
                        break;
                    }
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
            if ((m->from_disk || m->is_managed_pkg) && !m->has_conflict &&
                (m->enabled != m->loaded || m->disk_update_pending))
                m->restart_needed = true;
        }
        return;
    }

    // 6. Shadow-copy and LoadLibraryW each enabled SDK DLL in resolved topological order
    //    (verifying required dependencies actually activated before initializing dependents).
    load_sdk_dlls_in_order(ord.order, false);
}

// ---------------------------------------------------------------- Family 11 Networking Helpers

std::vector<wire::mods::ModManifestEntry> build_local_manifest_entries_locked()
{
    std::vector<wire::mods::ModManifestEntry> entries;
    for (const auto& m : g_mods) {
        // P0-3: Build compatibility manifests from effective runtime activation (still-loaded DLLs and
        // mounted packages stay in the manifest until restart/unload even if toggled enabled=false).
        if (!is_runtime_active_for_manifest(m->is_external_info, m->loaded))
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
        if (entries.size() >= wire::mods::kMaxManifestTotalEntries)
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
    uint32_t next_seq = 0u;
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
        if (msg.entries.size() > wire::mods::kMaxManifestEntries) {
            g_local_manifest_seq++;
            if (g_local_manifest_seq == 0u)
                g_local_manifest_seq = 1u;
            next_seq = g_local_manifest_seq;
        }
    }

    if (msg.entries.size() <= wire::mods::kMaxManifestEntries) {
        // Legacy v1.0 single-page format (byte-identical to v1.0: no pagination trailer).
        msg.page_index = 0u;
        msg.page_count = 1u;
        msg.total_entries = (uint32_t)msg.entries.size();
        msg.manifest_seq = 0u;
        net::Writer w;
        msg.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_MANIFEST, w);
        return;
    }

    if (!peer_supports_mods_v11(peer_id)) {
        // Backward compatibility for legacy mods 1.0 peers: cap at single 256-entry page.
        msg.entries.resize(wire::mods::kMaxManifestEntries);
        msg.page_index = 0u;
        msg.page_count = 1u;
        msg.total_entries = (uint32_t)msg.entries.size();
        msg.manifest_seq = 0u;
        net::Writer w;
        msg.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_MANIFEST, w);
        return;
    }

    auto pages = ManifestPageAssembler::paginate(msg, next_seq);
    for (const auto& page : pages) {
        net::Writer w;
        page.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_MANIFEST, w);
    }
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
    const bool peer_v11 = peer_supports_mods_v11(peer_id);
    std::vector<wire::mods::ModSyncMsg> batch;
    std::vector<wire::mods::ModBlobMsg> blob_announces;
    std::vector<std::pair<uint32_t, uint64_t>> sidecar_blob_refs;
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
        if (peer_v11) {
            // Late-join custom world object snapshot + OBJ_OP_SNAPSHOT_END sentinel.
            auto all_objs = g_world_objects.snapshot_all();
            for (const auto& rec : all_objs) {
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_OBJECT_OP;
                msg.mod_id_hash = rec.mod_id_hash;
                msg.target_net_id = (uint32_t)(rec.object_id & 0xFFFFFFFFull);
                msg.key = "wobj";
                msg.seq = rec.revision;
                msg.value = rec.to_payload(wire::mods::OBJ_OP_SPAWN).encode();
                batch.push_back(std::move(msg));
            }
            {
                wire::mods::WorldObjectPayload end_p;
                end_p.op = wire::mods::OBJ_OP_SNAPSHOT_END;
                end_p.owner_peer = 0u;
                end_p.object_id = 0u;
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_OBJECT_OP;
                msg.mod_id_hash = mod_id_hash(kWobjSnapshotSentinelId);
                msg.target_net_id = 0u;
                msg.key = "wobj";
                msg.value = end_p.encode();
                batch.push_back(std::move(msg));
            }
            // Late-join creation sidecars.
            for (const auto& [sk, owner] : g_sidecar_owners) {
                CreationSidecarRecord rec;
                if (!g_sidecars.get(sk.mod_id_hash, sk.creation_instance, sk.creation_group, rec))
                    continue;
                wire::mods::ModSyncMsg msg;
                msg.subkind = wire::mods::SYNC_CREATION_SIDECAR;
                msg.mod_id_hash = rec.mod_id_hash;
                msg.target_net_id = owner;
                msg.key = "sc";
                msg.seq = rec.revision;
                msg.value = rec.to_payload().encode();
                batch.push_back(std::move(msg));
                if (rec.blob_hash64 != 0ull)
                    sidecar_blob_refs.emplace_back(rec.mod_id_hash, rec.blob_hash64);
            }
        }
    }
    if (peer_v11) {
        // Late-join puppet ext states for active peers.
        for (uint32_t pid = 0u; pid < SC_MAX_PLAYERS; pid++) {
            if (pid == peer_id)
                continue;
            ScPuppetExtState ext{};
            if (!modsdk_hooks::get_peer_puppet_ext(pid, &ext))
                continue;
            wire::mods::PuppetExtPayload pp;
            pp.player_id = (uint8_t)pid;
            pp.pose_flags = ext.custom_flags;
            pp.extra[0] = ext.ext_f[0];
            pp.extra[1] = ext.ext_f[1];
            pp.extra[2] = ext.ext_f[2];
            pp.state_id = ext.seq;
            wire::mods::ModSyncMsg msg;
            msg.subkind = wire::mods::SYNC_PUPPET_EXT;
            msg.mod_id_hash = mod_id_hash(kPuppetExtFallbackModId);
            msg.target_net_id = pid;
            msg.key = "pext";
            msg.seq = ext.seq;
            msg.value = pp.encode();
            batch.push_back(std::move(msg));
        }
        // Announce locally cached blobs linked to creation sidecars.
        for (const auto& [mh, bh] : sidecar_blob_refs) {
            uint32_t bsz = 0u;
            if (!blob_cache_has(bh, &bsz) || bsz == 0u)
                continue;
            wire::mods::ModBlobMsg bm;
            bm.subkind = wire::mods::BLOB_ANNOUNCE;
            bm.flags = wire::mods::BF_BROADCAST;
            bm.sender_peer = 0u;
            bm.target_peer = peer_id;
            bm.mod_id_hash = mh;
            bm.blob_hash64 = bh;
            bm.total_size = bsz;
            bm.chunk_index = 0u;
            bm.chunk_count = (uint16_t)((bsz + wire::mods::kMaxBlobChunkBytes - 1u) / wire::mods::kMaxBlobChunkBytes);
            if (bm.valid_for_send())
                blob_announces.push_back(std::move(bm));
        }
    }
    for (const auto& m : batch) {
        if (!m.valid_for_send())
            continue;
        net::Writer w;
        m.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_SYNC, w);
    }
    for (const auto& bm : blob_announces) {
        net::Writer w;
        bm.write(w);
        g_ctx.sess->send_reliable_to(peer_id, net::MSG_MOD_BLOB, w);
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

            // 5. SDK v1.1: Content-addressed blobs + chunk split/reassembly + hash check + destroy-once
            {
                uint64_t bh = 0ull;
                check(api_blob_publish(sh, nullptr, 0u, 0u, &bh) == SC_ERR_INVALID_ARG,
                      "v1.1 blob_publish rejects len==0");
                uint8_t dummy_b = 1u;
                check(api_blob_publish(sh, &dummy_b, SC_BLOB_MAX_BYTES + 1u, 0u, &bh) == SC_ERR_TOO_LARGE,
                      "v1.1 blob_publish rejects >8MiB");

                std::vector<uint8_t> blob_in(70000u);
                for (size_t i = 0; i < blob_in.size(); i++)
                    blob_in[i] = (uint8_t)((i * 29u + 7u) & 0xFFu);
                check(api_blob_publish(sh, blob_in.data(), (uint32_t)blob_in.size(), 0u, &bh) == SC_OK &&
                          bh == content_hash64(blob_in),
                      "v1.1 blob_publish 70KiB");
                check(api_blob_has(sh, bh) == 1u, "v1.1 blob_has cached");
                uint32_t need_len = 0u;
                uint8_t tiny[8] = {};
                check(api_blob_read(sh, bh, tiny, sizeof(tiny), &need_len) == SC_ERR_BUFFER_TOO_SMALL &&
                          need_len == blob_in.size(),
                      "v1.1 blob_read reports BUFFER_TOO_SMALL and actual size");
                std::vector<uint8_t> blob_out(need_len);
                uint32_t got_len = 0u;
                check(api_blob_read(sh, bh, blob_out.data(), (uint32_t)blob_out.size(), &got_len) == SC_OK &&
                          got_len == blob_in.size() && blob_out == blob_in,
                      "v1.1 blob_read round-trip matches bytes");

                struct LocalBlobProbe {
                    int ok_hits = 0;
                    int destroyed = 0;
                    uint32_t rx = 0u;
                } bprobe{};
                auto bcb = +[](void* u, uint64_t, int32_t st, uint32_t rx, uint32_t tot, const uint8_t* d) SC_CDECL {
                    auto* p = static_cast<LocalBlobProbe*>(u);
                    if (st == SC_BLOB_OK && rx == tot && d != nullptr) {
                        p->ok_hits++;
                        p->rx = rx;
                    }
                };
                auto bdest = +[](void* u) SC_CDECL { static_cast<LocalBlobProbe*>(u)->destroyed++; };
                check(api_blob_request(sh, 0u, bh, bcb, &bprobe, bdest) == SC_OK && bprobe.ok_hits == 1 &&
                          bprobe.rx == blob_in.size() && bprobe.destroyed == 1,
                      "v1.1 blob_request local cache hit invokes SC_BLOB_OK and destroy once");

                // Chunk split + out-of-order reassembly + hash mismatch rejection
                auto chunks = BlobTransferAssembler::split_blob(1u, 0u, mod_id_hash(sinfo.id), blob_in.data(),
                                                                blob_in.size());
                check(chunks.size() == 3u, "v1.1 split_blob 70KiB -> 3 chunks");
                BlobTransferAssembler basm;
                BlobTransferAssembler::CompletedBlob comp;
                check(basm.push_chunk(1u, chunks[2], 1.0, &comp) == BlobTransferAssembler::Status::InProgress &&
                          basm.push_chunk(1u, chunks[0], 1.1, &comp) == BlobTransferAssembler::Status::InProgress &&
                          basm.push_chunk(1u, chunks[1], 1.2, &comp) == BlobTransferAssembler::Status::Complete &&
                          comp.data == blob_in,
                      "v1.1 BlobTransferAssembler out-of-order round-trip");
                auto bad_chunks = chunks;
                bad_chunks[1].payload[0] ^= 0xFFu;
                check(basm.push_chunk(1u, bad_chunks[0], 2.0) == BlobTransferAssembler::Status::InProgress &&
                          basm.push_chunk(1u, bad_chunks[1], 2.1) == BlobTransferAssembler::Status::InProgress &&
                          basm.push_chunk(1u, bad_chunks[2], 2.2) == BlobTransferAssembler::Status::HashMismatch,
                      "v1.1 BlobTransferAssembler rejects corrupted hash");

                // Clean up temporary selftest blob from memory and disk cache.
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    g_blob_mem_cache.erase(bh);
                }
                std::wstring bp = blob_disk_path_w(bh, false);
                if (!bp.empty())
                    DeleteFileW(bp.c_str());
            }

            // 6. SDK v1.1: Per-world binary files + path traversal / reserved name rejection
            {
                std::vector<uint8_t> wf(8192u, 0x5Au);
                for (const char* bad_k : {"", ".", "..", "../escape", "a/b", "a\\b", "C:file", "CON", "nul.bin", "bad."}) {
                    check(api_world_file_put(sh, bad_k, wf.data(), 4u) == SC_ERR_INVALID_ARG,
                          std::string("v1.1 world_file_put rejects unsafe key: ") + bad_k);
                }
                check(api_world_file_put(sh, "too_big.bin", wf.data(), SC_WORLD_FILE_MAX_BYTES + 1u) ==
                          SC_ERR_TOO_LARGE,
                      "v1.1 world_file_put rejects >4MiB");
                check(api_world_file_put(sh, "selftest_v11.bin", wf.data(), (uint32_t)wf.size()) == SC_OK,
                      "v1.1 world_file_put 8KiB");
                uint32_t wneed = 0u;
                uint8_t wtiny[4] = {};
                check(api_world_file_get(sh, "selftest_v11.bin", wtiny, sizeof(wtiny), &wneed) ==
                              SC_ERR_BUFFER_TOO_SMALL &&
                          wneed == wf.size(),
                      "v1.1 world_file_get reports BUFFER_TOO_SMALL");
                std::vector<uint8_t> wout(wneed);
                uint32_t wgot = 0u;
                check(api_world_file_get(sh, "selftest_v11.bin", wout.data(), (uint32_t)wout.size(), &wgot) == SC_OK &&
                          wgot == wf.size() && wout == wf,
                      "v1.1 world_file_get exact match");
                check(api_world_file_delete(sh, "selftest_v11.bin") == SC_OK, "v1.1 world_file_delete");
                check(api_world_file_get(sh, "selftest_v11.bin", wout.data(), (uint32_t)wout.size(), &wgot) ==
                          SC_ERR_NOT_FOUND,
                      "v1.1 world_file_get absent after delete");
            }

            // 7. SDK v1.1: Puppet extended state set/get + NaN rejection
            {
                const float nan_v = std::numeric_limits<float>::quiet_NaN();
                const float inf_v = std::numeric_limits<float>::infinity();
                check(api_puppet_set_local_ext(sh, 1u, nan_v, 0.f, 0.f) == SC_ERR_INVALID_ARG,
                      "v1.1 puppet_set_local_ext rejects NaN");
                check(api_puppet_set_local_ext(sh, 1u, 0.f, inf_v, 0.f) == SC_ERR_INVALID_ARG,
                      "v1.1 puppet_set_local_ext rejects Inf");
                const uint32_t lpid =
                    (g_ctx.sess && g_ctx.sess->connected()) ? (uint32_t)g_ctx.sess->my_id() : 0u;
                ScPuppetExtState prev_ext{};
                const bool had_prev = modsdk_hooks::get_peer_puppet_ext(lpid, &prev_ext);
                check(api_puppet_set_local_ext(sh, 0x15u, 1.25f, -2.5f, 3.75f) == SC_OK,
                      "v1.1 puppet_set_local_ext valid");
                ScPuppetExtState pext{};
                pext.struct_size = (uint32_t)sizeof(pext);
                check(api_puppet_get_peer_ext(sh, lpid, &pext) == SC_OK && pext.valid == 1u &&
                          pext.custom_flags == 0x15u && pext.ext_f[0] == 1.25f && pext.ext_f[1] == -2.5f &&
                          pext.ext_f[2] == 3.75f,
                      "v1.1 puppet_get_peer_ext reads back exact state");
                if (had_prev) {
                    modsdk_hooks::set_peer_puppet_ext(lpid, prev_ext);
                } else {
                    modsdk_hooks::clear_peer_puppet_ext(lpid);
                    std::lock_guard<std::mutex> lk(g_mu);
                    g_local_puppet_ext = {};
                }
            }

            // 8. SDK v1.1: World objects upsert/get/list/remove + subscriber callback & destroy-once
            {
                struct WobjProbe {
                    std::vector<uint32_t> events;
                    int destroyed = 0;
                } wprobe{};
                auto wcb = +[](void* u, uint32_t evk, const ScWorldObjectState*, const uint8_t*, uint32_t) SC_CDECL {
                    static_cast<WobjProbe*>(u)->events.push_back(evk);
                };
                auto wdest = +[](void* u) SC_CDECL { static_cast<WobjProbe*>(u)->destroyed++; };
                uint64_t wsub = api_world_obj_subscribe(sh, wcb, &wprobe, wdest);
                check(wsub != SC_WOBJ_SUB_INVALID, "v1.1 world_obj_subscribe");

                ScWorldObjectState wost{};
                wost.struct_size = (uint32_t)sizeof(wost);
                wost.obj_id = 0ull;
                check(api_world_obj_upsert(sh, &wost, nullptr, 0u) == SC_ERR_INVALID_ARG,
                      "v1.1 world_obj_upsert rejects obj_id==0");
                wost.obj_id = 777ull;
                wost.planet_id = 99u;
                wost.stage_mode = modes::kCreature;
                wost.scale = 1.75f;
                wost.quat[3] = 1.0f;
                uint8_t cdata[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};
                check(api_world_obj_upsert(sh, &wost, cdata, SC_WOBJ_MAX_CUSTOM_BYTES + 1u) == SC_ERR_TOO_LARGE,
                      "v1.1 world_obj_upsert rejects >512B custom");
                check(api_world_obj_upsert(sh, &wost, cdata, sizeof(cdata)) == SC_OK,
                      "v1.1 world_obj_upsert spawn");
                wost.scale = 2.5f;
                check(api_world_obj_upsert(sh, &wost, cdata, sizeof(cdata)) == SC_OK,
                      "v1.1 world_obj_upsert update");

                // In solo/host mode, local store applies immediately; verify get/list/remove/callbacks.
                if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() == net::Role::Host) {
                    ScWorldObjectState got_st{};
                    got_st.struct_size = (uint32_t)sizeof(got_st);
                    uint8_t cback[16] = {};
                    uint32_t clen = 0u;
                    check(api_world_obj_get(sh, 777ull, &got_st, cback, 4u, &clen) == SC_ERR_BUFFER_TOO_SMALL &&
                              clen == sizeof(cdata),
                          "v1.1 world_obj_get BUFFER_TOO_SMALL");
                    check(api_world_obj_get(sh, 777ull, &got_st, cback, sizeof(cback), &clen) == SC_OK &&
                              got_st.scale == 2.5f && got_st.stage_mode == modes::kCreature &&
                              memcmp(cback, cdata, sizeof(cdata)) == 0,
                          "v1.1 world_obj_get round-trip");
                    uint64_t ids[8] = {};
                    uint32_t cnt = 0u;
                    check(api_world_obj_list(sh, 99u, ids, 8u, &cnt) == SC_OK && cnt == 1u && ids[0] == 777ull,
                          "v1.1 world_obj_list by planet");
                    check(api_world_obj_remove(sh, 777ull) == SC_OK, "v1.1 world_obj_remove");
                    check(wprobe.events.size() == 3u && wprobe.events[0] == SC_WOBJ_SPAWN &&
                              wprobe.events[1] == SC_WOBJ_UPDATE && wprobe.events[2] == SC_WOBJ_REMOVE,
                          "v1.1 world_obj subscriber events SPAWN->UPDATE->REMOVE");
                }
                check(api_world_obj_unsubscribe(sh, wsub) == SC_OK && wprobe.destroyed == 1,
                      "v1.1 world_obj_unsubscribe invokes destroy once");
            }

            // 9. SDK v1.1: Creation sidecar set/get + subscriber callback & destroy-once
            {
                struct ScProbe {
                    int hits = 0;
                    int destroyed = 0;
                    uint64_t blob = 0ull;
                } scprobe{};
                auto sccb = +[](void* u, const ScCreationSidecarInfo* info, const uint8_t*, uint32_t len) SC_CDECL {
                    auto* p = static_cast<ScProbe*>(u);
                    if (info && len == 32u) {
                        p->hits++;
                        p->blob = info->blob_hash64;
                    }
                };
                auto scdest = +[](void* u) SC_CDECL { static_cast<ScProbe*>(u)->destroyed++; };
                uint64_t scsub = api_creation_sidecar_subscribe(sh, sccb, &scprobe, scdest);
                check(scsub != SC_SIDECAR_SUB_INVALID, "v1.1 creation_sidecar_subscribe");

                ScResourceKey bad_ck{0u, 0x2B978C46u, 0x40626200u};
                uint8_t meta[32] = {};
                memset(meta, 0x6Bu, sizeof(meta));
                check(api_creation_sidecar_set(sh, &bad_ck, 0ull, meta, sizeof(meta)) == SC_ERR_INVALID_ARG,
                      "v1.1 creation_sidecar_set rejects instance==0");
                ScResourceKey good_ck{0x7F112233u, 0x2B978C46u, 0x40626200u};
                check(api_creation_sidecar_set(sh, &good_ck, 0xABCD1234567890EFull, meta,
                                               SC_SIDECAR_MAX_META_BYTES + 1u) == SC_ERR_TOO_LARGE,
                      "v1.1 creation_sidecar_set rejects >8192B");
                check(api_creation_sidecar_set(sh, &good_ck, 0xABCD1234567890EFull, meta, sizeof(meta)) == SC_OK,
                      "v1.1 creation_sidecar_set valid");
                if (!g_ctx.sess || !g_ctx.sess->connected() || g_ctx.sess->role() == net::Role::Host) {
                    check(scprobe.hits == 1 && scprobe.blob == 0xABCD1234567890EFull,
                          "v1.1 creation_sidecar subscriber fired");
                    ScCreationSidecarInfo scinfo{};
                    scinfo.struct_size = (uint32_t)sizeof(scinfo);
                    uint8_t mback[32] = {};
                    uint32_t mlen = 0u;
                    check(api_creation_sidecar_get(sh, &good_ck, &scinfo, mback, 4u, &mlen) == SC_ERR_BUFFER_TOO_SMALL &&
                              mlen == sizeof(meta),
                          "v1.1 creation_sidecar_get BUFFER_TOO_SMALL");
                    check(api_creation_sidecar_get(sh, &good_ck, &scinfo, mback, sizeof(mback), &mlen) == SC_OK &&
                              scinfo.blob_hash64 == 0xABCD1234567890EFull && memcmp(mback, meta, sizeof(meta)) == 0,
                          "v1.1 creation_sidecar_get round-trip");
                    check(api_creation_sidecar_set(sh, &good_ck, 0ull, nullptr, 0u) == SC_OK &&
                              api_creation_sidecar_get(sh, &good_ck, &scinfo, mback, sizeof(mback), &mlen) ==
                                  SC_ERR_NOT_FOUND,
                          "v1.1 creation_sidecar_set(0, null, 0) removes sidecar");
                }
                check(api_creation_sidecar_unsubscribe(sh, scsub) == SC_OK && scprobe.destroyed == 1,
                      "v1.1 creation_sidecar_unsubscribe invokes destroy once");
            }

            // 10. SDK v1.1: mLibs classifier + multi-page manifest (>256 entries) round-trip
            {
                auto ml_cls = classify_file("custom_overhaul.package", false, true);
                check(ml_cls.cls == FileClassification::CustomPackage && !ml_cls.is_stock,
                      "v1.1 mLibs .package classifier");
                wire::mods::ModManifestMsg big;
                big.sender_peer = 1u;
                for (uint32_t i = 0; i < 600u; i++) {
                    wire::mods::ModManifestEntry e;
                    e.id = "mlib.pkg_" + std::to_string(i);
                    e.version = "1.0.0";
                    e.kind = (uint8_t)ModKind::Package;
                    e.tier = (uint8_t)ModTier::AssetCompat;
                    e.content_hash64 = 0x1000ull + i;
                    big.entries.push_back(std::move(e));
                }
                auto pages = ManifestPageAssembler::paginate(big, 9u);
                check(pages.size() == 3u, "v1.1 paginate 600 entries -> 3 pages");
                ManifestPageAssembler pasm;
                ManifestPageAssembler::CompletedManifest done;
                for (size_t i = 0; i < pages.size(); i++) {
                    net::Writer pw;
                    pages[i].write(pw);
                    net::Reader pr(pw.data.data(), pw.size());
                    wire::mods::ModManifestMsg dec;
                    check(dec.read(pr), "v1.1 decode manifest page");
                    auto st = pasm.push_page(1u, dec, &done);
                    check(i + 1 < pages.size() ? st == ManifestPageAssembler::Status::InProgress
                                               : st == ManifestPageAssembler::Status::Complete,
                          "v1.1 ManifestPageAssembler reassembly status");
                }
                check(done.entries.size() == 600u && done.entries[599].id == "mlib.pkg_599",
                      "v1.1 multi-page manifest 600-entry round-trip");
            }

            // 11. SDK v1.1: d3d_inside_overlay() returns 0 outside overlay and tracks atomic bridge
            {
                check(api_d3d_inside_overlay() == 0u, "v1.1 d3d_inside_overlay() == 0 outside overlay");
                modsdk_hooks::set_d3d_inside_overlay(true);
                check(api_d3d_inside_overlay() == 1u, "v1.1 d3d_inside_overlay() reflects true");
                modsdk_hooks::set_d3d_inside_overlay(false);
                check(api_d3d_inside_overlay() == 0u, "v1.1 d3d_inside_overlay() restored to 0");
            }

            // 12. SDK v1.1: Strict MSG_MOD_SYNC per-subkind authority & guest-spoof rejection (subkinds 0..3)
            {
                for (uint8_t sk = 0u; sk <= wire::mods::SYNC_WORLD_STORE; sk++) {
                    check(!mod_sync_subkind_allowed(sk, true, 1u), "v1.1 host rejects guest subkind 0..3");
                    check(!mod_sync_subkind_allowed(sk, false, 1u), "v1.1 client rejects non-host subkind 0..3");
                    check(mod_sync_subkind_allowed(sk, false, 0u), "v1.1 client accepts host subkind 0..3");
                }
                for (uint8_t sk = wire::mods::SYNC_PUPPET_EXT; sk <= wire::mods::SYNC_CREATION_SIDECAR; sk++) {
                    check(mod_sync_subkind_allowed(sk, true, 1u), "v1.1 host accepts guest subkind 4..6");
                    check(!mod_sync_subkind_allowed(sk, false, 1u), "v1.1 client rejects non-host subkind 4..6");
                    check(mod_sync_subkind_allowed(sk, false, 0u), "v1.1 client accepts host subkind 4..6");
                }
                uint32_t drops_before = 0u;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    drops_before = g_sync_auth_drops;
                }
                for (uint8_t sk = 0u; sk <= wire::mods::SYNC_WORLD_STORE; sk++) {
                    wire::mods::ModSyncMsg spoof;
                    spoof.subkind = sk;
                    spoof.mod_id_hash = mod_id_hash(sinfo.id);
                    spoof.target_net_id = 0u;
                    spoof.key = (sk == wire::mods::SYNC_OPTION) ? "host_only" : "spoof_k";
                    spoof.value = {1, 0, 0, 0};
                    net::Writer sw;
                    spoof.write(sw);
                    net::Reader sr(sw.data.data(), sw.size());
                    on_mod_sync(1u, sr);
                }
                uint32_t drops_after = 0u;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    drops_after = g_sync_auth_drops;
                }
                int32_t sv_after = -1;
                check(api_ui_get_option_int(sh, "host_only", &sv_after) == SC_OK && sv_after == 0,
                      "v1.1 guest-spoofed SYNC_OPTION did not overwrite host_only");
                if (g_ctx.sess) {
                    check(drops_after == drops_before + 4u,
                          "v1.1 on_mod_sync dropped all 4 guest-spoofed subkinds 0..3");
                }
            }

            // 13. Zero-ABI-break @claim: lookup via api_find_mod()
            {
                ScModInfo cinfo{};
                cinfo.abi_version = SC_MOD_ABI_VERSION;
                cinfo.struct_size = (uint32_t)sizeof(cinfo);
                cinfo.id = "selftest.claim_probe";
                cinfo.name = "Claim Probe";
                cinfo.version = "1.0.0";
                cinfo.kind = SC_MOD_KIND_MODAPI_BRIDGE;
                cinfo.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
                static constexpr const char* kProbeClaims[2] = {
                    "compathub.yield.sporeeat-spainter",
                    "GA.Checkpoints",
                };
                ScModDescriptor cdesc{};
                cdesc.struct_size = (uint32_t)sizeof(cdesc);
                cdesc.claim_count = 2u;
                cdesc.claims = kProbeClaims;
                ScModHandle ch = SC_MOD_HANDLE_INVALID;
                check(api_register_mod(&cinfo, &cdesc, &ch) == SC_OK && ch != SC_MOD_HANDLE_INVALID,
                      "claim_probe register_mod with claims");
                if (ch != SC_MOD_HANDLE_INVALID) {
                    ScModQueryInfo qi{};
                    qi.struct_size = (uint32_t)sizeof(qi);
                    check(api_find_mod("@claim:compathub.yield.sporeeat-spainter", &qi) == SC_OK &&
                              std::string(qi.id) == "selftest.claim_probe",
                          "api_find_mod @claim: exact match");
                    qi.struct_size = (uint32_t)sizeof(qi);
                    check(api_find_mod("@claim:ga.checkpoints", &qi) == SC_OK &&
                              std::string(qi.id) == "selftest.claim_probe",
                          "api_find_mod @claim: case-insensitive match");
                    qi.struct_size = (uint32_t)sizeof(qi);
                    check(api_find_mod("@claim:compathub.yield.nonexistent", &qi) == SC_ERR_NOT_FOUND,
                          "api_find_mod @claim: missing returns NOT_FOUND");
                    qi.struct_size = (uint32_t)sizeof(qi);
                    check(api_find_mod("@claim:", &qi) == SC_ERR_INVALID_ARG,
                          "api_find_mod @claim: empty returns INVALID_ARG");
                    check(api_unregister_mod(ch) == SC_OK, "claim_probe unregister_mod");
                    qi.struct_size = (uint32_t)sizeof(qi);
                    check(api_find_mod("@claim:compathub.yield.sporeeat-spainter", &qi) == SC_ERR_NOT_FOUND,
                          "api_find_mod @claim: cleared after unregister");
                }
            }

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
    if (sub == "v11") {
        auto resolve_v11_handle = [&]() -> ScModHandle {
            std::lock_guard<std::mutex> lk(g_mu);
            if (ModRecord* hm = find_mod_by_id_locked("example.hello_coop")) {
                if (hm->loaded && hm->handle != SC_MOD_HANDLE_INVALID)
                    return hm->handle;
            }
            for (const auto& m : g_mods) {
                if (m->loaded && m->handle != SC_MOD_HANDLE_INVALID)
                    return m->handle;
            }
            return SC_MOD_HANDLE_INVALID;
        };
        auto parse_hex32 = [](const char* s) -> uint32_t {
            return (s && *s) ? (uint32_t)strtoul(s, nullptr, 16) : 0u;
        };
        auto parse_hex64 = [](const char* s) -> uint64_t {
            return (s && *s) ? (uint64_t)strtoull(s, nullptr, 16) : 0ull;
        };
        ScModHandle mh = resolve_v11_handle();
        if (mh == SC_MOD_HANDLE_INVALID) {
            say("v11: error=no_loaded_mod");
            return 1;
        }
        std::string act = argc > 2 ? to_lower_ascii(argv[2]) : "";
        if (act == "blob_pub" && argc >= 4) {
            uint32_t sz = (uint32_t)strtoul(argv[3], nullptr, 10);
            uint32_t salt = argc >= 5 ? (uint32_t)strtoul(argv[4], nullptr, 10) : 0u;
            if (sz == 0u || sz > SC_BLOB_MAX_BYTES) {
                say("v11 blob_pub: rc=-1");
                return 1;
            }
            std::vector<uint8_t> buf(sz);
            for (uint32_t i = 0; i < sz; i++)
                buf[i] = (uint8_t)((i * 31u + 17u + salt) & 0xFFu);
            uint64_t h = 0ull;
            int32_t rc = api_blob_publish(mh, buf.data(), sz, wire::mods::BF_BROADCAST, &h);
            say("v11 blob_pub: rc=" + std::to_string(rc) + " hash=" + hash64_full(h) + " size=" + std::to_string(sz));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "blob_req" && argc >= 5) {
            uint32_t peer = (uint32_t)strtoul(argv[3], nullptr, 10);
            uint64_t h = parse_hex64(argv[4]);
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_diag_blob_cb = DiagBlobCbState{h, -1, 0u, 0u, 0u, false};
            }
            auto cb = +[](void*, uint64_t bh, int32_t st, uint32_t rx, uint32_t tot, const uint8_t*) SC_CDECL {
                std::lock_guard<std::mutex> lk(g_mu);
                g_diag_blob_cb.hash = bh;
                g_diag_blob_cb.status = st;
                g_diag_blob_cb.rx = rx;
                g_diag_blob_cb.total = tot;
                if (st == SC_BLOB_PROGRESS)
                    g_diag_blob_cb.progress_hits++;
                else
                    g_diag_blob_cb.done = true;
            };
            int32_t rc = api_blob_request(mh, peer, h, cb, nullptr, nullptr);
            say("v11 blob_req: rc=" + std::to_string(rc) + " hash=" + hash64_full(h));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "blob_status" && argc >= 4) {
            uint64_t h = parse_hex64(argv[3]);
            uint8_t has = api_blob_has(mh, h);
            uint32_t len = 0u;
            if (has)
                api_blob_read(mh, h, nullptr, 0u, &len);
            DiagBlobCbState st{};
            {
                std::lock_guard<std::mutex> lk(g_mu);
                st = g_diag_blob_cb;
            }
            say("v11 blob_status: has=" + std::to_string((int)has) + " size=" + std::to_string(len) +
                " cb_status=" + std::to_string(st.status) + " cb_rx=" + std::to_string(st.rx) +
                " cb_total=" + std::to_string(st.total) + " cb_prog=" + std::to_string(st.progress_hits) +
                " cb_done=" + std::to_string(st.done ? 1 : 0));
            return 0;
        }
        if (act == "wobj_upsert" && argc >= 7) {
            ScWorldObjectState st{};
            st.struct_size = (uint32_t)sizeof(st);
            st.obj_id = (uint64_t)strtoull(argv[3], nullptr, 10);
            st.planet_id = (uint32_t)strtoul(argv[4], nullptr, 10);
            st.scale = (float)atof(argv[5]);
            st.type_id = 0x563131u;
            st.quat[3] = 1.0f;
            std::string tag = argv[6];
            st.custom_len = (uint32_t)tag.size();
            int32_t rc = api_world_obj_upsert(mh, &st, reinterpret_cast<const uint8_t*>(tag.data()), (uint32_t)tag.size());
            say("v11 wobj_upsert: rc=" + std::to_string(rc) + " id=" + std::to_string((unsigned long long)st.obj_id));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "wobj_get" && argc >= 4) {
            uint64_t oid = (uint64_t)strtoull(argv[3], nullptr, 10);
            ScWorldObjectState st{};
            st.struct_size = (uint32_t)sizeof(st);
            uint8_t cbuf[SC_WOBJ_MAX_CUSTOM_BYTES] = {};
            uint32_t clen = 0u;
            int32_t rc = api_world_obj_get(mh, oid, &st, cbuf, (uint32_t)sizeof(cbuf), &clen);
            std::string cstr(reinterpret_cast<const char*>(cbuf), clen);
            char line[256];
            snprintf(line, sizeof line, "v11 wobj_get: rc=%d owner=%u planet=%u scale=%.2f custom=%s", (int)rc,
                     st.owner_peer, st.planet_id, st.scale, cstr.c_str());
            say(line);
            return 0;
        }
        if (act == "wobj_remove" && argc >= 4) {
            uint64_t oid = (uint64_t)strtoull(argv[3], nullptr, 10);
            int32_t rc = api_world_obj_remove(mh, oid);
            say("v11 wobj_remove: rc=" + std::to_string(rc) + " id=" + std::to_string((unsigned long long)oid));
            return 0;
        }
        if (act == "sidecar_set" && argc >= 7) {
            ScResourceKey ck{parse_hex32(argv[3]), 0x2B978C46u, parse_hex32(argv[4])};
            uint64_t bh = parse_hex64(argv[5]);
            std::string meta = argv[6];
            int32_t rc = api_creation_sidecar_set(mh, &ck, bh, reinterpret_cast<const uint8_t*>(meta.data()),
                                                  (uint32_t)meta.size());
            say("v11 sidecar_set: rc=" + std::to_string(rc));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "sidecar_get" && argc >= 5) {
            ScResourceKey ck{parse_hex32(argv[3]), 0x2B978C46u, parse_hex32(argv[4])};
            ScCreationSidecarInfo info{};
            info.struct_size = (uint32_t)sizeof(info);
            uint8_t mbuf[512] = {};
            uint32_t mlen = 0u;
            int32_t rc = api_creation_sidecar_get(mh, &ck, &info, mbuf, (uint32_t)sizeof(mbuf), &mlen);
            std::string mstr(reinterpret_cast<const char*>(mbuf), std::min<uint32_t>(mlen, (uint32_t)sizeof(mbuf)));
            say("v11 sidecar_get: rc=" + std::to_string(rc) + " owner=" + std::to_string(info.owner_peer) +
                " blob=" + hash64_full(info.blob_hash64) + " meta=" + mstr);
            return 0;
        }
        if (act == "pext_set" && argc >= 7) {
            uint32_t fl = parse_hex32(argv[3]);
            float f0 = (float)atof(argv[4]);
            float f1 = (float)atof(argv[5]);
            float f2 = (float)atof(argv[6]);
            int32_t rc = api_puppet_set_local_ext(mh, fl, f0, f1, f2);
            say("v11 pext_set: rc=" + std::to_string(rc));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "pext_get" && argc >= 4) {
            uint32_t pid = (uint32_t)strtoul(argv[3], nullptr, 10);
            ScPuppetExtState ext{};
            ext.struct_size = (uint32_t)sizeof(ext);
            int32_t rc = api_puppet_get_peer_ext(mh, pid, &ext);
            char line[256];
            snprintf(line, sizeof line, "v11 pext_get: rc=%d valid=%u flags=0x%x f=%.2f,%.2f,%.2f seq=%u", (int)rc,
                     (unsigned)ext.valid, ext.custom_flags, ext.ext_f[0], ext.ext_f[1], ext.ext_f[2], ext.seq);
            say(line);
            return 0;
        }
        say("usage: coop.mods v11 <blob_pub|blob_req|blob_status|wobj_upsert|wobj_get|wobj_remove|sidecar_set|sidecar_get|pext_set|pext_get>");
        return 1;
    }
    if (sub == "sim_native") {
        std::string act = argc > 2 ? to_lower_ascii(argv[2]) : "";
        if (act == "register" && argc >= 5) {
            std::string id = argv[3];
            std::string name = argv[4];
            std::vector<const char*> claim_ptrs;
            for (int i = 5; i < argc && claim_ptrs.size() < 16u; ++i) {
                if (argv[i] && argv[i][0] != '\0')
                    claim_ptrs.push_back(argv[i]);
            }
            ScModInfo sinfo{};
            sinfo.abi_version = SC_MOD_ABI_VERSION;
            sinfo.struct_size = (uint32_t)sizeof(sinfo);
            sinfo.id = id.c_str();
            sinfo.name = name.c_str();
            sinfo.version = "1.0.0";
            sinfo.author = "sim_native";
            sinfo.description = "Simulated native ModAPI bridge mod";
            sinfo.kind = SC_MOD_KIND_MODAPI_BRIDGE;
            sinfo.tier = SC_MOD_TIER_GAMEPLAY_SYNC;
            sinfo.flags = SC_MOD_FLAG_USES_NET;

            ScModDescriptor sdesc{};
            sdesc.struct_size = (uint32_t)sizeof(sdesc);
            sdesc.claim_count = (uint32_t)claim_ptrs.size();
            sdesc.claims = claim_ptrs.empty() ? nullptr : claim_ptrs.data();

            ScModHandle h = SC_MOD_HANDLE_INVALID;
            int32_t rc = api_register_mod(&sinfo, claim_ptrs.empty() ? nullptr : &sdesc, &h);
            if (rc == SC_OK && h != SC_MOD_HANDLE_INVALID) {
                std::lock_guard<std::mutex> lk(g_mu);
                g_sim_native_mods[id] = h;
            }
            say("sim_native register: rc=" + std::to_string(rc) + " id=" + id +
                " handle=" + std::to_string(static_cast<unsigned>(h)));
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "unregister" && argc >= 4) {
            std::string id = argv[3];
            ScModHandle h = SC_MOD_HANDLE_INVALID;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto it = g_sim_native_mods.find(id);
                if (it != g_sim_native_mods.end()) {
                    h = it->second;
                    g_sim_native_mods.erase(it);
                }
            }
            int32_t rc = (h != SC_MOD_HANDLE_INVALID) ? api_unregister_mod(h) : SC_ERR_NOT_FOUND;
            say("sim_native unregister: rc=" + std::to_string(rc) + " id=" + id);
            return rc == SC_OK ? 0 : 1;
        }
        if (act == "clear") {
            std::map<std::string, ScModHandle> to_clear;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                to_clear.swap(g_sim_native_mods);
            }
            size_t cleared = 0u;
            for (const auto& [_, h] : to_clear) {
                if (h != SC_MOD_HANDLE_INVALID && api_unregister_mod(h) == SC_OK)
                    ++cleared;
            }
            say("sim_native clear: count=" + std::to_string(cleared));
            return 0;
        }
        say("usage: coop.mods sim_native <register <id> <name> [claim...] | unregister <id> | clear>");
        return 1;
    }
    say("usage: coop.mods [list | enable <id> | disable <id> | rescan | policy <warn|strict|allow> | diff | diag | test_rpc <msg> | selftest | v11 ... | sim_native ...]");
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
    modsdk_hooks::set_creation_transfer_observer(on_creation_transfer_observer);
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
    g_shutting_down.store(false, std::memory_order_release);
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

    // 2. Keep store cache hydrated whenever a world store opens/closes (after frame_local_update -> store::tick),
    //    and dispatch any deferred SC_HOOK_WORLD_CHANGE / SC_HOOK_WORLD_ENTER against resolved current-frame state.
    PendingWorldTransition pending_world{};
    uint32_t prev_world_id = 0;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        g_store_cache.on_tick_ready();
        hydrate_store_from_disk_locked(false);
        if (g_pending_world_transition.pending) {
            pending_world = g_pending_world_transition;
            g_pending_world_transition = {};
            prev_world_id = g_last_world_id;
        }
    }
    if (pending_world.pending) {
        const bool is_closing = (pending_world.to_stage < 0);
        const uint32_t new_w =
            is_closing ? 0u : (g_ctx.world ? g_ctx.world() : pending_world.to_world_serial);
        const uint32_t raw_m = g_ctx.mode ? g_ctx.mode() : 0u;
        const std::string wname = is_closing ? std::string() : (g_ctx.world_name ? g_ctx.world_name() : std::string());
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_last_world_id = new_w;
        }
        if (modsdk_hooks::has_hooks(SC_HOOK_WORLD_CHANGE)) {
            ScEvWorldChange ev{};
            ev.struct_size = sizeof(ev);
            ev.prev_world_id = prev_world_id;
            ev.new_world_id = new_w;
            ev.new_world_name = wname.c_str();
            modsdk_hooks::dispatch(SC_HOOK_WORLD_CHANGE, &ev);
        }
        if (!is_closing && new_w != 0 && modsdk_hooks::has_hooks(SC_HOOK_WORLD_ENTER)) {
            ScEvWorldEnter ev{};
            ev.struct_size = sizeof(ev);
            ev.world_id = new_w;
            ev.stage = (uint32_t)stage_from_mode(raw_m);
            ev.is_host = (g_ctx.sess && g_ctx.sess->connected() && g_ctx.sess->role() == net::Role::Host) ? 1u : 0u;
            ev.is_resumed = 0u;
            ev.world_name = wname.c_str();
            modsdk_hooks::dispatch(SC_HOOK_WORLD_ENTER, &ev);
        }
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

    // 3b. SDK v1.1: Pump rate-limited outbound blob chunks, prune stale inbound blob transfers,
    //     and emit 20 Hz SYNC_PUPPET_EXT updates (reliable on non-zero -> zero reset).
    if (in_sess) {
        // Outbound blob TX pump (bounded per-peer per-tick + BlobTransferLimiter, round-robin over descriptors).
        struct OutboundBlobPkt {
            uint8_t wire_dest = 0;
            wire::mods::ModBlobMsg msg;
        };
        std::vector<OutboundBlobPkt> tx_batch;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!g_blob_tx_descs.empty()) {
                std::map<uint8_t, size_t> per_peer_sent;
                bool made_progress = true;
                while (made_progress && !g_blob_tx_descs.empty()) {
                    made_progress = false;
                    const size_t round_n = g_blob_tx_descs.size();
                    for (size_t i = 0; i < round_n; i++) {
                        BlobTxDesc desc = std::move(g_blob_tx_descs.front());
                        g_blob_tx_descs.pop_front();
                        if (!desc.data || desc.data->empty() || desc.next_chunk >= desc.chunk_count)
                            continue;
                        const size_t off = (size_t)desc.next_chunk * wire::mods::kMaxBlobChunkBytes;
                        if (off >= desc.data->size())
                            continue;
                        const size_t chunk_len =
                            std::min<size_t>(wire::mods::kMaxBlobChunkBytes, desc.data->size() - off);
                        const size_t wire_bytes = chunk_len + 26u;
                        if (per_peer_sent[desc.wire_dest] < kMaxBlobTxChunksPerTickPerPeer &&
                            g_blob_tx_limiter.allow(desc.wire_dest, wire_bytes, now)) {
                            wire::mods::ModBlobMsg ch;
                            ch.subkind = wire::mods::BLOB_CHUNK;
                            ch.flags = desc.flags;
                            ch.sender_peer = desc.sender_peer;
                            ch.target_peer = desc.target_peer;
                            ch.mod_id_hash = desc.mod_id_hash;
                            ch.blob_hash64 = desc.blob_hash64;
                            ch.total_size = desc.total_bytes;
                            ch.chunk_index = desc.next_chunk;
                            ch.chunk_count = desc.chunk_count;
                            ch.payload.assign(desc.data->data() + off, desc.data->data() + off + chunk_len);
                            tx_batch.push_back({desc.wire_dest, std::move(ch)});
                            per_peer_sent[desc.wire_dest]++;
                            desc.next_chunk++;
                            made_progress = true;
                        }
                        if (desc.next_chunk < desc.chunk_count)
                            g_blob_tx_descs.push_back(std::move(desc));
                    }
                }
            }
        }
        for (const auto& q : tx_batch) {
            net::Writer w;
            q.msg.write(w);
            g_ctx.sess->send_reliable_to(q.wire_dest, net::MSG_MOD_BLOB, w);
        }

        // Prune stale inbound blob transfers (> 30 s idle), stale relayed Guest->Guest requests,
        // and fail expired pending requests.
        struct ExpiredBlobReq {
            std::shared_ptr<CallbackBox<ScBlobCallbackFn>> cb;
            uint64_t hash = 0;
            uint32_t total = 0;
        };
        std::vector<ExpiredBlobReq> expired;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            g_blob_assembler.prune_stale(now, kBlobStaleSec);
            g_relayed_blob_reqs.erase(
                std::remove_if(g_relayed_blob_reqs.begin(), g_relayed_blob_reqs.end(),
                               [now](const RelayedBlobReq& r) { return now - r.timestamp_sec >= kBlobStaleSec; }),
                g_relayed_blob_reqs.end());
            for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
                if (now - it->last_activity >= kBlobStaleSec) {
                    if (it->cb)
                        expired.push_back({std::move(it->cb), it->blob_hash64, it->total_bytes});
                    it = g_pending_blob_reqs.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto& ex : expired) {
            if (ex.cb && ex.cb->fn && !ex.cb->removed.load(std::memory_order_acquire))
                ex.cb->fn(ex.cb->user, ex.hash, SC_BLOB_ERROR, 0u, ex.total, nullptr);
        }

        // 20 Hz SYNC_PUPPET_EXT transmission (unreliable during active pose, reliable on non-zero -> zero reset).
        bool send_pext = false;
        bool send_pext_reliable = false;
        LocalPuppetExt pext_snap{};
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (g_local_puppet_ext.has_value) {
                const bool non_zero = g_local_puppet_ext.custom_flags != 0u || g_local_puppet_ext.f[0] != 0.f ||
                                      g_local_puppet_ext.f[1] != 0.f || g_local_puppet_ext.f[2] != 0.f;
                const double elapsed = now - g_local_puppet_ext.last_send_sec;
                if ((g_local_puppet_ext.dirty && elapsed >= kPuppetExtSendIntervalSec) ||
                    (non_zero && elapsed >= kPuppetExtKeepaliveSec)) {
                    send_pext_reliable = (!non_zero && g_local_puppet_ext.last_sent_non_zero);
                    g_local_puppet_ext.dirty = false;
                    g_local_puppet_ext.last_send_sec = now;
                    g_local_puppet_ext.last_sent_non_zero = non_zero;
                    pext_snap = g_local_puppet_ext;
                    send_pext = true;
                }
            }
        }
        if (send_pext) {
            wire::mods::PuppetExtPayload pp;
            pp.player_id = g_ctx.sess->my_id();
            pp.pose_flags = pext_snap.custom_flags;
            pp.extra[0] = pext_snap.f[0];
            pp.extra[1] = pext_snap.f[1];
            pp.extra[2] = pext_snap.f[2];
            pp.state_id = pext_snap.seq;
            wire::mods::ModSyncMsg msg;
            msg.subkind = wire::mods::SYNC_PUPPET_EXT;
            msg.mod_id_hash =
                pext_snap.mod_id_hash ? pext_snap.mod_id_hash : mod_id_hash(kPuppetExtFallbackModId);
            msg.target_net_id = pp.player_id;
            msg.key = "pext";
            msg.seq = pext_snap.seq;
            msg.value = pp.encode();
            if (msg.valid_for_send()) {
                if (g_ctx.sess->role() == net::Role::Host) {
                    broadcast_v11_sync_from_host(msg, -1, !send_pext_reliable);
                } else if (peer_supports_mods_v11(0u)) {
                    net::Writer w;
                    msg.write(w);
                    if (send_pext_reliable)
                        g_ctx.sess->send_reliable_to(0u, net::MSG_MOD_SYNC, w);
                    else
                        g_ctx.sess->send_unreliable_to(0u, net::MSG_MOD_SYNC, w);
                }
            }
        }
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
    if (!g_initialized.load(std::memory_order_acquire))
        return;
    if (g_shutting_down.exchange(true, std::memory_order_acq_rel))
        return;

    // P1-3: Emit SC_HOOK_SESSION_END with reason=3 (unload) BEFORE tearing down SDK hooks/mods when in-session.
    bool was_in_session = (g_ctx.sess && g_ctx.sess->connected());
    {
        std::lock_guard<std::mutex> lk(g_mu);
        was_in_session = was_in_session || g_session_started;
        g_session_started = false;
        g_pending_world_transition = {};
    }
    if (was_in_session && modsdk_hooks::has_hooks(SC_HOOK_SESSION_END)) {
        modsdk_hooks::set_session_authority(SC_ROLE_SOLO, SC_PEER_INVALID);
        ScEvSessionEnd ev{};
        ev.struct_size = sizeof(ev);
        ev.reason = kSdkSessionEndUnload;
        modsdk_hooks::dispatch(SC_HOOK_SESSION_END, &ev);
    }

    g_initialized.store(false, std::memory_order_release);

    // Clean up any simulated native bridge mods registered via `coop.mods sim_native`.
    {
        std::map<std::string, ScModHandle> sim_mods;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            sim_mods.swap(g_sim_native_mods);
        }
        for (const auto& [_, h] : sim_mods) {
            if (h != SC_MOD_HANDLE_INVALID)
                api_unregister_mod(h);
        }
    }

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
    g_pending_dll_after_pkg.store(false, std::memory_order_release);
    g_hotkey_count.store(0u, std::memory_order_release);
    modsdk_hooks::set_creation_transfer_observer(nullptr);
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
        for (auto& br : g_pending_blob_reqs)
            if (br.cb) {
                br.cb->removed.store(true, std::memory_order_release);
                dropped.blob_reqs.push_back(std::move(br.cb));
            }
        for (auto& ws : g_wobj_subs)
            if (ws.cb) {
                ws.cb->removed.store(true, std::memory_order_release);
                dropped.wobj_subs.push_back(std::move(ws.cb));
            }
        for (auto& scs : g_sidecar_subs)
            if (scs.cb) {
                scs.cb->removed.store(true, std::memory_order_release);
                dropped.sidecar_subs.push_back(std::move(scs.cb));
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
        g_resolved_load_order.clear();
        g_packages.clear();
        g_channels.clear();
        g_kv_subs.clear();
        g_ext_subs.clear();
        g_hotkeys.clear();
        g_peer_manifests.clear();
        g_peer_reports.clear();
        g_net_limiter.clear();
        g_manifest_page_limiter.clear();
        g_manifest_assembler.clear();
        g_blob_rx_limiter.clear();
        g_blob_tx_limiter.clear();
        g_blob_ctrl_limiter.clear();
        g_blob_announce_limiter.clear();
        g_blob_assembler.clear();
        g_blob_mem_cache.clear();
        g_pending_blob_reqs.clear();
        g_blob_tx_descs.clear();
        g_relayed_blob_reqs.clear();
        g_blob_advertised.clear();
        g_local_puppet_ext = {};
        g_peer_puppet_ext_seq.clear();
        g_world_objects.clear_all();
        g_wobj_subs.clear();
        g_sidecars.clear_all();
        g_sidecar_owners.clear();
        g_sidecars_by_creation.clear();
        g_sidecar_subs.clear();
        g_sync_kv.clear();
        g_entity_ext.clear();
        g_world_store_cache.clear();
        g_player_store_cache.clear();
        g_store_cache.reset();
        g_pending_world_transition = {};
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

    return evaluate_strict_handshake(local, peer_has_mods, peer_mods, reject_reason);
}

void on_peer_connected(uint8_t peer_id)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess || !g_ctx.sess->connected())
        return;
    sync_session_authority();
    if (g_ctx.sess->role() == net::Role::Client && peer_id == 0u) {
        // P1-7: Clear solo-mode replicated state (including g_sync_kv and g_entity_ext) before receiving
        // Host's authoritative snapshot while keeping subscription callbacks (g_kv_subs / g_ext_subs) intact.
        bool host_has_m = false;
        net::ModHandshakeDigest hdm{};
        const bool got_host_mods = g_ctx.sess->host_mods(host_has_m, hdm) && host_has_m;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (got_host_mods && hdm.policy_flags <= (uint16_t)MismatchPolicy::Allow)
                g_host_policy = (MismatchPolicy)hdm.policy_flags;
            g_local_puppet_ext = {};
            g_peer_puppet_ext_seq.clear();
            g_world_objects.clear_all();
            g_sidecars.clear_all();
            g_sidecar_owners.clear();
            g_sidecars_by_creation.clear();
            g_sync_kv.clear();
            g_entity_ext.clear();
            g_world_store_cache.clear();
            g_player_store_cache.clear();
            g_store_cache.reset();
        }
        modsdk_hooks::clear_all_peer_puppet_ext();
    }
    send_manifest_to_peer(peer_id, wire::mods::MF_NONE, 0u, "");
    if (g_ctx.sess->role() == net::Role::Host && peer_id != 0)
        push_host_sync_state_to_peer(peer_id);
}

void on_mod_manifest(uint8_t from, net::Reader& r)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess)
        return;
    const bool is_host = g_ctx.sess->role() == net::Role::Host;
    const double now = g_H ? g_H->time_seconds() : 0.0;
    // Exempt trusted Host (peer 0) on Client so 16-page connect + ACK manifest bursts are never throttled.
    if (is_host || from != 0u) {
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_manifest_page_limiter.allow(from, now)) {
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

    ManifestPageAssembler::CompletedManifest completed;
    ModMatchReport report;
    MismatchPolicy cur_policy = MismatchPolicy::Warn;
    {
        std::lock_guard<std::mutex> lk(g_mu);
        auto st = g_manifest_assembler.push_page(from, msg, &completed);
        if (st != ManifestPageAssembler::Status::Complete)
            return;
        cur_policy = g_policy;
        g_peer_manifests[from] = completed.entries;
        auto local = build_local_manifest_entries_locked();
        if (is_host) {
            report = compute_mod_diff(local, completed.entries, g_policy);
        } else {
            if (from == 0)
                g_host_policy = (MismatchPolicy)completed.mismatch_policy;
            report = compute_mod_diff(completed.entries, local, g_host_policy);
        }
        g_peer_reports[from] = report;
    }

    std::string pname = g_ctx.sess->name_of(from);
    if (g_H && g_M)
        g_H->log(g_M, SK_INFO, "modsdk: manifest from %s (peer %u, %zu mods): %s", pname.c_str(), from,
                 completed.entries.size(), report.summary.c_str());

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
        if (!(completed.msg_flags & wire::mods::MF_IS_ACK)) {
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
                    known_active = mod->loaded;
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
    wire::mods::ModSyncMsg msg;
    if (!msg.read(r))
        return;

    const bool is_host = (g_ctx.sess->role() == net::Role::Host);
    if (!mod_sync_subkind_allowed(msg.subkind, is_host, from)) {
        uint32_t drops = 0u;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            drops = ++g_sync_auth_drops;
        }
        if (drops <= 5u || drops % 50u == 0u) {
            if (g_H && g_M)
                g_H->log(g_M, SK_WARN,
                         "modsdk: rejected unauthorized MSG_MOD_SYNC subkind=%u from peer %u (is_host=%d, drops=%u)",
                         (unsigned)msg.subkind, (unsigned)from, is_host ? 1 : 0, drops);
        }
        return;
    }

    // Rate-limit Guest -> Host v1.1 sync packets so guests cannot flood Host state or relay buffers.
    if (is_host) {
        const double now = g_H ? g_H->time_seconds() : 0.0;
        std::lock_guard<std::mutex> lk(g_mu);
        if (!g_net_limiter.allow(from, msg.mod_id_hash, msg.value.size() + 16u, now))
            return;
    }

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
    } else if (msg.subkind == wire::mods::SYNC_PUPPET_EXT) {
        wire::mods::PuppetExtPayload pp;
        if (!pp.decode(msg.value))
            return;
        const uint32_t seq = msg.seq ? msg.seq : pp.state_id;
        if (is_host) {
            // Host authoritatively stamps sender peer ID (never trust guest-claimed player_id).
            pp.player_id = from;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto it = g_peer_puppet_ext_seq.find(from);
                if (it != g_peer_puppet_ext_seq.end() && seq != 0u && (int32_t)(seq - it->second) < 0)
                    return;
                g_peer_puppet_ext_seq[from] = seq;
            }
            ScPuppetExtState prev_st{};
            const bool had_prev = modsdk_hooks::get_peer_puppet_ext(from, &prev_st);
            const bool prev_non_zero = had_prev && (prev_st.custom_flags != 0u || prev_st.ext_f[0] != 0.f ||
                                                    prev_st.ext_f[1] != 0.f || prev_st.ext_f[2] != 0.f);
            const bool new_non_zero = pp.pose_flags != 0u || pp.extra[0] != 0.f || pp.extra[1] != 0.f ||
                                      pp.extra[2] != 0.f;
            const bool relay_reliable = (prev_non_zero && !new_non_zero);

            ScPuppetExtState st{};
            st.struct_size = (uint32_t)sizeof(st);
            st.peer_id = from;
            st.custom_flags = pp.pose_flags;
            st.seq = seq;
            st.ext_f[0] = pp.extra[0];
            st.ext_f[1] = pp.extra[1];
            st.ext_f[2] = pp.extra[2];
            st.valid = 1u;
            modsdk_hooks::set_peer_puppet_ext(from, st);

            wire::mods::ModSyncMsg relay = msg;
            relay.target_net_id = from;
            relay.seq = seq;
            relay.value = pp.encode();
            broadcast_v11_sync_from_host(relay, from, !relay_reliable);
        } else {
            if (pp.player_id >= 8u || pp.player_id == g_ctx.sess->my_id())
                return;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                auto it = g_peer_puppet_ext_seq.find(pp.player_id);
                if (it != g_peer_puppet_ext_seq.end() && seq != 0u && (int32_t)(seq - it->second) < 0)
                    return;
                g_peer_puppet_ext_seq[pp.player_id] = seq;
            }
            ScPuppetExtState st{};
            st.struct_size = (uint32_t)sizeof(st);
            st.peer_id = pp.player_id;
            st.custom_flags = pp.pose_flags;
            st.seq = seq;
            st.ext_f[0] = pp.extra[0];
            st.ext_f[1] = pp.extra[1];
            st.ext_f[2] = pp.extra[2];
            st.valid = 1u;
            modsdk_hooks::set_peer_puppet_ext(pp.player_id, st);
        }
    } else if (msg.subkind == wire::mods::SYNC_OBJECT_OP) {
        wire::mods::WorldObjectPayload op;
        if (!op.decode(msg.value))
            return;
        if (is_host) {
            if (op.op == wire::mods::OBJ_OP_SNAPSHOT_END)
                return; // Guests cannot emit snapshot end sentinels.
            std::vector<std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>> subs;
            WorldObjectRecord rec;
            uint32_t ev_kind = SC_WOBJ_SPAWN;
            uint8_t wire_op = wire::mods::OBJ_OP_SPAWN;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                ModRecord* mod = find_mod_by_hash_locked(msg.mod_id_hash);
                if (!mod || !mod->enabled || !mod->loaded)
                    return;
                if (op.op == wire::mods::OBJ_OP_SPAWN || op.op == wire::mods::OBJ_OP_UPDATE) {
                    WorldObjectRecord prev;
                    const bool existed = g_world_objects.get(msg.mod_id_hash, op.object_id, prev);
                    if (existed && prev.owner_peer != from)
                        return; // Guests cannot overwrite another player's world object.
                    if (!existed &&
                        (g_world_objects.peer_count(msg.mod_id_hash, from) >= kMaxWorldObjectsPerGuestPerMod ||
                         g_world_objects.non_host_count(msg.mod_id_hash) >= kMaxWorldObjectsAllGuestsPerMod)) {
                        return; // Cap Guest world object quota below kMaxPerMod so Host is never starved.
                    }
                    op.owner_peer = from;
                    rec = WorldObjectRecord::from_payload(msg.mod_id_hash, op);
                    rec.owner_peer = from;
                    rec.revision = existed ? (prev.revision + 1u) : 1u;
                    if (!g_world_objects.upsert(rec))
                        return;
                    ev_kind = existed ? SC_WOBJ_UPDATE : SC_WOBJ_SPAWN;
                    wire_op = existed ? wire::mods::OBJ_OP_UPDATE : wire::mods::OBJ_OP_SPAWN;
                } else if (op.op == wire::mods::OBJ_OP_REMOVE) {
                    if (!g_world_objects.get(msg.mod_id_hash, op.object_id, rec))
                        return;
                    if (rec.owner_peer != from)
                        return; // Guests can only remove objects they own.
                    g_world_objects.remove(msg.mod_id_hash, op.object_id);
                    rec.revision++;
                    ev_kind = SC_WOBJ_REMOVE;
                    wire_op = wire::mods::OBJ_OP_REMOVE;
                } else {
                    return;
                }
                for (const auto& s : g_wobj_subs) {
                    if (s.mod_id_hash == msg.mod_id_hash && s.cb && s.cb->fn)
                        subs.push_back(s.cb);
                }
            }
            wire::mods::ModSyncMsg bcast;
            bcast.subkind = wire::mods::SYNC_OBJECT_OP;
            bcast.mod_id_hash = msg.mod_id_hash;
            bcast.target_net_id = (uint32_t)(rec.object_id & 0xFFFFFFFFull);
            bcast.key = "wobj";
            bcast.seq = rec.revision;
            bcast.value = rec.to_payload(wire_op).encode();
            broadcast_v11_sync_from_host(bcast, -1, false); // Echo authoritatively to all v1.1 guests including sender.

            ScWorldObjectState sc_st = wobj_record_to_sc(rec);
            if (ev_kind == SC_WOBJ_REMOVE)
                sc_st.custom_len = 0u;
            const uint8_t* cptr = (ev_kind == SC_WOBJ_REMOVE || rec.custom_data.empty()) ? nullptr : rec.custom_data.data();
            const uint32_t clen = (ev_kind == SC_WOBJ_REMOVE) ? 0u : (uint32_t)rec.custom_data.size();
            for (const auto& cb : subs) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, ev_kind, &sc_st, cptr, clen);
            }
        } else {
            if (op.op == wire::mods::OBJ_OP_SNAPSHOT_END) {
                const uint32_t sentinel_h = mod_id_hash(kWobjSnapshotSentinelId);
                std::vector<std::pair<uint32_t, std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>>> subs;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    for (const auto& s : g_wobj_subs) {
                        if (s.cb && s.cb->fn && (msg.mod_id_hash == sentinel_h || s.mod_id_hash == msg.mod_id_hash))
                            subs.emplace_back(s.mod_id_hash, s.cb);
                    }
                }
                for (const auto& [mh, cb] : subs) {
                    if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire)) {
                        ScWorldObjectState empty_st{};
                        empty_st.struct_size = (uint32_t)sizeof(empty_st);
                        empty_st.mod_id_hash = mh;
                        cb->fn(cb->user, SC_WOBJ_SNAPSHOT_END, &empty_st, nullptr, 0u);
                    }
                }
                return;
            }
            std::vector<std::shared_ptr<CallbackBox<ScWorldObjCallbackFn>>> subs;
            WorldObjectRecord rec;
            uint32_t ev_kind = SC_WOBJ_SPAWN;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                if (op.op == wire::mods::OBJ_OP_SPAWN || op.op == wire::mods::OBJ_OP_UPDATE) {
                    WorldObjectRecord prev;
                    const bool existed = g_world_objects.get(msg.mod_id_hash, op.object_id, prev);
                    rec = WorldObjectRecord::from_payload(msg.mod_id_hash, op);
                    if (!g_world_objects.upsert(rec))
                        return;
                    ev_kind = existed ? SC_WOBJ_UPDATE : SC_WOBJ_SPAWN;
                } else if (op.op == wire::mods::OBJ_OP_REMOVE) {
                    if (!g_world_objects.get(msg.mod_id_hash, op.object_id, rec))
                        rec = WorldObjectRecord::from_payload(msg.mod_id_hash, op);
                    g_world_objects.remove(msg.mod_id_hash, op.object_id);
                    ev_kind = SC_WOBJ_REMOVE;
                } else {
                    return;
                }
                for (const auto& s : g_wobj_subs) {
                    if (s.mod_id_hash == msg.mod_id_hash && s.cb && s.cb->fn)
                        subs.push_back(s.cb);
                }
            }
            ScWorldObjectState sc_st = wobj_record_to_sc(rec);
            if (ev_kind == SC_WOBJ_REMOVE)
                sc_st.custom_len = 0u;
            const uint8_t* cptr = (ev_kind == SC_WOBJ_REMOVE || rec.custom_data.empty()) ? nullptr : rec.custom_data.data();
            const uint32_t clen = (ev_kind == SC_WOBJ_REMOVE) ? 0u : (uint32_t)rec.custom_data.size();
            for (const auto& cb : subs) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, ev_kind, &sc_st, cptr, clen);
            }
        }
    } else if (msg.subkind == wire::mods::SYNC_CREATION_SIDECAR) {
        wire::mods::CreationSidecarPayload sp;
        if (!sp.decode(msg.value))
            return;
        const bool is_remove = (sp.flags & wire::mods::SIDECAR_FLAG_REMOVE) != 0;
        uint32_t owner_peer = is_host ? (uint32_t)from : (msg.target_net_id < SC_MAX_PLAYERS ? msg.target_net_id : 0u);
        CreationSidecarRecord rec = CreationSidecarRecord::from_payload(msg.mod_id_hash, sp);
        std::vector<std::shared_ptr<CallbackBox<ScCreationSidecarCallbackFn>>> subs;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            const SidecarIndexKey idx{rec.mod_id_hash, rec.creation_instance, rec.creation_group};
            if (is_host) {
                ModRecord* mod = find_mod_by_hash_locked(msg.mod_id_hash);
                if (!mod || !mod->enabled || !mod->loaded)
                    return;
                auto oit = g_sidecar_owners.find(idx);
                if (is_remove) {
                    if (oit == g_sidecar_owners.end() || oit->second != from)
                        return; // Drop unowned or absent Guest remove requests.
                } else {
                    if (oit != g_sidecar_owners.end() && oit->second != from)
                        return; // Guests cannot overwrite another player's creation sidecar.
                    if (oit == g_sidecar_owners.end()) {
                        size_t guest_cnt = 0u;
                        size_t all_guests_cnt = 0u;
                        for (const auto& [k, own] : g_sidecar_owners) {
                            if (k.mod_id_hash != rec.mod_id_hash)
                                continue;
                            if (own == from)
                                guest_cnt++;
                            if (own != 0u)
                                all_guests_cnt++;
                        }
                        if (guest_cnt >= kMaxSidecarsPerGuestPerMod ||
                            all_guests_cnt >= kMaxSidecarsAllGuestsPerMod) {
                            return; // Cap Guest sidecar quota below kMaxPerMod so Host is never starved.
                        }
                    }
                }
                CreationSidecarRecord prev;
                const bool existed = g_sidecars.get(rec.mod_id_hash, rec.creation_instance, rec.creation_group, prev);
                rec.revision = existed ? (prev.revision + 1u) : 1u;
            }
            if (is_remove) {
                g_sidecars.remove(rec.mod_id_hash, rec.creation_instance, rec.creation_group);
                g_sidecar_owners.erase(idx);
                auto cit = g_sidecars_by_creation.find({rec.creation_instance, rec.creation_group});
                if (cit != g_sidecars_by_creation.end()) {
                    cit->second.erase(rec.mod_id_hash);
                    if (cit->second.empty())
                        g_sidecars_by_creation.erase(cit);
                }
            } else {
                if (!g_sidecars.set(rec))
                    return;
                g_sidecar_owners[idx] = owner_peer;
                g_sidecars_by_creation[{rec.creation_instance, rec.creation_group}].insert(rec.mod_id_hash);
                for (const auto& s : g_sidecar_subs) {
                    if (s.mod_id_hash == msg.mod_id_hash && s.cb && s.cb->fn)
                        subs.push_back(s.cb);
                }
            }
        }
        if (is_host) {
            wire::mods::ModSyncMsg relay;
            relay.subkind = wire::mods::SYNC_CREATION_SIDECAR;
            relay.mod_id_hash = rec.mod_id_hash;
            relay.target_net_id = from;
            relay.key = "sc";
            relay.seq = rec.revision;
            relay.value = rec.to_payload().encode();
            // Echo authoritatively to all v1.1 Guests including sender so Guest state stays in sync with Host.
            broadcast_v11_sync_from_host(relay, -1, false);
        }
        if (!is_remove) {
            const ScCreationSidecarInfo info = sidecar_record_to_sc(rec, owner_peer);
            for (const auto& cb : subs) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, &info, rec.metadata.empty() ? nullptr : rec.metadata.data(),
                           (uint32_t)rec.metadata.size());
            }
        }
    }
}

void on_mod_blob(uint8_t from, net::Reader& r)
{
    if (!g_initialized.load(std::memory_order_acquire) || !g_ctx.sess || !g_ctx.sess->connected())
        return;
    wire::mods::ModBlobMsg msg;
    if (!msg.read(r))
        return;

    const bool is_host = (g_ctx.sess->role() == net::Role::Host);
    const uint8_t my_id = g_ctx.sess->my_id();
    const double now = g_H ? g_H->time_seconds() : 0.0;

    if (!is_host && from != 0u)
        return;
    if (is_host) {
        if (from == 0u || from >= SC_MAX_PLAYERS)
            return;
        msg.sender_peer = from; // Authoritative sender stamping
        std::lock_guard<std::mutex> lk(g_mu);
        ModRecord* mod = find_mod_by_hash_locked(msg.mod_id_hash);
        if (!mod || !mod->enabled || !mod->loaded)
            return;
        // Rate-limit Guest blob control packets (ANNOUNCE/REQUEST/NOT_FOUND) before any cache/disk/relay work.
        if (msg.subkind != wire::mods::BLOB_CHUNK && !g_blob_ctrl_limiter.allow(from, now)) {
            static uint32_t ctrl_drops = 0u;
            if (++ctrl_drops <= 5u || ctrl_drops % 50u == 0u) {
                if (g_H && g_M)
                    g_H->log(g_M, SK_WARN, "modsdk: rate-limited MSG_MOD_BLOB ctrl subkind=%u from peer %u (%u drops)",
                             (unsigned)msg.subkind, (unsigned)from, ctrl_drops);
            }
            return;
        }
    }

    auto send_not_found = [&](uint8_t dest_peer, uint8_t target_peer) {
        wire::mods::ModBlobMsg nf;
        nf.subkind = wire::mods::BLOB_NOT_FOUND;
        nf.flags = wire::mods::BF_NONE;
        nf.sender_peer = my_id;
        nf.target_peer = target_peer;
        nf.mod_id_hash = msg.mod_id_hash;
        nf.blob_hash64 = msg.blob_hash64;
        net::Writer w;
        nf.write(w);
        g_ctx.sess->send_reliable_to(dest_peer, net::MSG_MOD_BLOB, w);
    };

    auto blob_sender_matches = [&](const PendingBlobReq& req) -> bool {
        // On Client, Host (msg.sender_peer == 0u) is authoritative (may answer from cache or report
        // unavailable target); relayed Guest packets carry Host-stamped msg.sender_peer != 0u and
        // MUST strictly match req.requested_peer so peer 2 can never sabotage peer 0 or peer 3 downloads.
        return (!is_host && msg.sender_peer == 0u) || req.requested_peer == msg.sender_peer;
    };

    if (msg.subkind == wire::mods::BLOB_ANNOUNCE) {
        bool should_relay = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            const auto key = std::make_pair(msg.mod_id_hash, msg.blob_hash64);
            auto it = g_blob_advertised.find(key);
            if (it != g_blob_advertised.end() && it->second.count(msg.sender_peer) > 0u)
                return; // Duplicate announce: ignore without N-1 broadcast amplification.
            size_t peer_adv = 0u;
            for (const auto& [_, peers] : g_blob_advertised)
                if (peers.count(msg.sender_peer) > 0u)
                    peer_adv++;
            if (peer_adv < kMaxBlobAdvertisedPerPeer &&
                (g_blob_advertised.size() < kMaxBlobAdvertised || it != g_blob_advertised.end())) {
                if (!is_host || g_blob_announce_limiter.allow(from, now)) {
                    g_blob_advertised[key].insert(msg.sender_peer);
                    should_relay = is_host;
                }
            }
        }
        if (should_relay)
            broadcast_v11_blob_from_host(msg, from);
        return;
    }

    if (msg.subkind == wire::mods::BLOB_REQUEST) {
        auto try_enqueue_desc_locked = [&](const std::shared_ptr<const std::vector<uint8_t>>& data) -> int {
            // Returns: 1 = queued or already queued, 0 = queue full.
            size_t peer_active = 0u;
            for (const auto& d : g_blob_tx_descs) {
                if (d.wire_dest == from) {
                    peer_active++;
                    if (d.mod_id_hash == msg.mod_id_hash && d.blob_hash64 == msg.blob_hash64 &&
                        d.target_peer == msg.sender_peer)
                        return 1;
                }
            }
            if (g_blob_tx_descs.size() >= kMaxBlobTxActiveTotal || peer_active >= kMaxBlobTxActivePerPeer)
                return 0;
            BlobTxDesc desc;
            desc.wire_dest = from;
            desc.sender_peer = my_id;
            desc.target_peer = msg.sender_peer;
            desc.flags = wire::mods::BF_NONE;
            desc.mod_id_hash = msg.mod_id_hash;
            desc.blob_hash64 = msg.blob_hash64;
            desc.total_bytes = (uint32_t)data->size();
            desc.chunk_count =
                (uint16_t)((data->size() + wire::mods::kMaxBlobChunkBytes - 1u) / wire::mods::kMaxBlobChunkBytes);
            desc.next_chunk = 0u;
            desc.data = data;
            g_blob_tx_descs.push_back(std::move(desc));
            return 1;
        };

        // Check duplicate / queue caps & RAM cache under g_mu FIRST (zero disk I/O or 8 MiB alloc/hash before check).
        bool tx_full = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            size_t peer_active = 0u;
            for (const auto& d : g_blob_tx_descs) {
                if (d.wire_dest == from) {
                    peer_active++;
                    if (d.mod_id_hash == msg.mod_id_hash && d.blob_hash64 == msg.blob_hash64 &&
                        d.target_peer == msg.sender_peer)
                        return; // Duplicate in-flight request: ignore with zero alloc/I/O.
                }
            }
            tx_full = (g_blob_tx_descs.size() >= kMaxBlobTxActiveTotal || peer_active >= kMaxBlobTxActivePerPeer);
            if (auto cached = g_blob_mem_cache.get_shared(msg.blob_hash64); cached && !cached->empty()) {
                if (!tx_full && try_enqueue_desc_locked(cached) == 1)
                    return;
                // Local cache hit, but TX descriptor cap is saturated -> reply cleanly instead of 30s hang.
                tx_full = true;
            }
        }
        if (tx_full) {
            // Only bypass to Guest->Guest relay if this request targeted another Guest and wasn't locally served.
            if (!is_host || msg.target_peer == 0u || msg.target_peer == from || msg.target_peer >= SC_MAX_PLAYERS ||
                !peer_supports_mods_v11(msg.target_peer)) {
                send_not_found(from, msg.sender_peer);
                return;
            }
        } else {
            // Not in RAM cache and TX headroom exists -> load once from verified disk cache (outside g_mu).
            if (auto disk_data = blob_cache_load_shared(msg.blob_hash64); disk_data && !disk_data->empty()) {
                int enq = 0;
                {
                    std::lock_guard<std::mutex> lk(g_mu);
                    enq = try_enqueue_desc_locked(disk_data);
                }
                if (enq == 0)
                    send_not_found(from, msg.sender_peer);
                return;
            }
        }

        // Host relays Guest->Guest BLOB_REQUEST only with an active tracked entry in g_relayed_blob_reqs.
        if (is_host && msg.target_peer != 0u && msg.target_peer != from && msg.target_peer < SC_MAX_PLAYERS &&
            peer_supports_mods_v11(msg.target_peer)) {
            bool relay_allowed = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                g_relayed_blob_reqs.erase(
                    std::remove_if(g_relayed_blob_reqs.begin(), g_relayed_blob_reqs.end(),
                                   [now](const RelayedBlobReq& rr) { return now - rr.timestamp_sec >= kBlobStaleSec; }),
                    g_relayed_blob_reqs.end());
                bool found = false;
                for (auto& rr : g_relayed_blob_reqs) {
                    if (rr.requester_peer == from && rr.target_peer == msg.target_peer &&
                        rr.mod_id_hash == msg.mod_id_hash && rr.blob_hash64 == msg.blob_hash64) {
                        rr.timestamp_sec = now;
                        rr.chunks_relayed = 0u;
                        found = true;
                        relay_allowed = true;
                        break;
                    }
                }
                if (!found && g_relayed_blob_reqs.size() < kMaxRelayedBlobReqs) {
                    g_relayed_blob_reqs.push_back(
                        RelayedBlobReq{from, msg.target_peer, msg.mod_id_hash, msg.blob_hash64, now, 0u});
                    relay_allowed = true;
                }
            }
            if (relay_allowed) {
                net::Writer w;
                msg.write(w);
                g_ctx.sess->send_reliable_to(msg.target_peer, net::MSG_MOD_BLOB, w);
                return;
            }
        }
        send_not_found(from, msg.sender_peer);
        return;
    }

    if (msg.subkind == wire::mods::BLOB_CHUNK) {
        {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!g_blob_rx_limiter.allow(from, msg.payload.size() + 26u, now)) {
                static uint32_t blob_drops = 0u;
                if (++blob_drops <= 5u || blob_drops % 50u == 0u) {
                    if (g_H && g_M)
                        g_H->log(g_M, SK_WARN, "modsdk: rate-limited MSG_MOD_BLOB chunk from peer %u (%u drops)",
                                 (unsigned)from, blob_drops);
                }
                return;
            }
        }
        if (is_host && msg.target_peer != 0u && msg.target_peer != from && msg.target_peer < SC_MAX_PLAYERS &&
            peer_supports_mods_v11(msg.target_peer)) {
            bool relay_authorized = false;
            bool host_wants = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                for (auto it = g_relayed_blob_reqs.begin(); it != g_relayed_blob_reqs.end(); ++it) {
                    if (it->requester_peer == msg.target_peer && it->target_peer == from &&
                        it->mod_id_hash == msg.mod_id_hash && it->blob_hash64 == msg.blob_hash64 &&
                        now - it->timestamp_sec < kBlobStaleSec) {
                        relay_authorized = true;
                        it->timestamp_sec = now;
                        it->chunks_relayed++;
                        if (it->chunks_relayed >= msg.chunk_count)
                            g_relayed_blob_reqs.erase(it);
                        break;
                    }
                }
                for (const auto& req : g_pending_blob_reqs) {
                    if (req.mod_id_hash == msg.mod_id_hash && req.blob_hash64 == msg.blob_hash64 &&
                        blob_sender_matches(req)) {
                        host_wants = true;
                        break;
                    }
                }
            }
            if (relay_authorized) {
                net::Writer w;
                msg.write(w);
                g_ctx.sess->send_reliable_to(msg.target_peer, net::MSG_MOD_BLOB, w);
            }
            if (!host_wants)
                return;
        }

        struct ProgNotify {
            std::shared_ptr<CallbackBox<ScBlobCallbackFn>> cb;
            uint32_t rx = 0u;
            uint32_t total = 0u;
        };
        std::vector<ProgNotify> prog_list;
        std::vector<std::shared_ptr<CallbackBox<ScBlobCallbackFn>>> done_list;
        std::vector<std::shared_ptr<CallbackBox<ScBlobCallbackFn>>> err_list;
        BlobTransferAssembler::CompletedBlob completed;
        bool is_complete = false;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            bool any_req = false;
            for (const auto& req : g_pending_blob_reqs) {
                if (req.mod_id_hash == msg.mod_id_hash && req.blob_hash64 == msg.blob_hash64 &&
                    blob_sender_matches(req)) {
                    any_req = true;
                    break;
                }
            }
            if (!any_req)
                return; // Reject unsolicited or mismatched-originator chunks before allocating assembler state.

            auto st = g_blob_assembler.push_chunk(msg.sender_peer, msg, now, &completed);
            if (st == BlobTransferAssembler::Status::InProgress) {
                for (auto& req : g_pending_blob_reqs) {
                    if (req.mod_id_hash == msg.mod_id_hash && req.blob_hash64 == msg.blob_hash64 &&
                        blob_sender_matches(req)) {
                        req.last_activity = now;
                        req.total_bytes = msg.total_size;
                        req.received_bytes =
                            std::min<uint32_t>(msg.total_size, req.received_bytes + (uint32_t)msg.payload.size());
                        if (req.cb && req.cb->fn)
                            prog_list.push_back({req.cb, req.received_bytes, msg.total_size});
                    }
                }
            } else if (st == BlobTransferAssembler::Status::Duplicate) {
                for (auto& req : g_pending_blob_reqs) {
                    if (req.mod_id_hash == msg.mod_id_hash && req.blob_hash64 == msg.blob_hash64 &&
                        blob_sender_matches(req))
                        req.last_activity = now;
                }
            } else if (st == BlobTransferAssembler::Status::Complete) {
                is_complete = true;
                for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
                    if (it->mod_id_hash == msg.mod_id_hash && it->blob_hash64 == msg.blob_hash64) {
                        if (it->cb)
                            done_list.push_back(std::move(it->cb));
                        it = g_pending_blob_reqs.erase(it);
                    } else {
                        ++it;
                    }
                }
            } else {
                // HashMismatch or Rejected: fail ONLY requests matching this originator.
                for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
                    if (it->mod_id_hash == msg.mod_id_hash && it->blob_hash64 == msg.blob_hash64 &&
                        blob_sender_matches(*it)) {
                        if (it->cb)
                            err_list.push_back(std::move(it->cb));
                        it = g_pending_blob_reqs.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
        }

        for (const auto& pn : prog_list) {
            if (pn.cb && pn.cb->fn && !pn.cb->removed.load(std::memory_order_acquire))
                pn.cb->fn(pn.cb->user, msg.blob_hash64, SC_BLOB_PROGRESS, pn.rx, pn.total, nullptr);
        }
        if (is_complete) {
            blob_cache_put(completed.blob_hash64, completed.data.data(), completed.data.size());
            const uint32_t tot = (uint32_t)completed.data.size();
            const uint8_t* ptr = completed.data.empty() ? nullptr : completed.data.data();
            for (const auto& cb : done_list) {
                if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                    cb->fn(cb->user, completed.blob_hash64, SC_BLOB_OK, tot, tot, ptr);
            }
        }
        for (const auto& cb : err_list) {
            if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                cb->fn(cb->user, msg.blob_hash64, SC_BLOB_ERROR, 0u, msg.total_size, nullptr);
        }
        return;
    }

    if (msg.subkind == wire::mods::BLOB_NOT_FOUND) {
        if (is_host && msg.target_peer != 0u && msg.target_peer != from && msg.target_peer < SC_MAX_PLAYERS &&
            peer_supports_mods_v11(msg.target_peer)) {
            bool relay_authorized = false;
            {
                std::lock_guard<std::mutex> lk(g_mu);
                for (auto it = g_relayed_blob_reqs.begin(); it != g_relayed_blob_reqs.end(); ++it) {
                    if (it->requester_peer == msg.target_peer && it->target_peer == from &&
                        it->mod_id_hash == msg.mod_id_hash && it->blob_hash64 == msg.blob_hash64) {
                        g_relayed_blob_reqs.erase(it);
                        relay_authorized = true;
                        break;
                    }
                }
            }
            if (relay_authorized) {
                net::Writer w;
                msg.write(w);
                g_ctx.sess->send_reliable_to(msg.target_peer, net::MSG_MOD_BLOB, w);
            }
        }
        std::vector<std::shared_ptr<CallbackBox<ScBlobCallbackFn>>> nf_list;
        {
            std::lock_guard<std::mutex> lk(g_mu);
            for (auto it = g_pending_blob_reqs.begin(); it != g_pending_blob_reqs.end();) {
                if (it->mod_id_hash == msg.mod_id_hash && it->blob_hash64 == msg.blob_hash64 &&
                    blob_sender_matches(*it)) {
                    if (it->cb)
                        nf_list.push_back(std::move(it->cb));
                    it = g_pending_blob_reqs.erase(it);
                } else {
                    ++it;
                }
            }
        }
        for (const auto& cb : nf_list) {
            if (cb && cb->fn && !cb->removed.load(std::memory_order_acquire))
                cb->fn(cb->user, msg.blob_hash64, SC_BLOB_NOT_FOUND, 0u, 0u, nullptr);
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
                 "va=%u/%uMB(free=%uMB,maxblk=%uMB,laa=%u) net_rx=%llu/%lluB(drop=%llu) diag_rpc=%u/%u "
                 "v11(blobs=%zu wobj=%zu sidecars=%zu auth_drops=%u)\n",
                 mismatch_policy_name(g_policy), g_mods.size(), g_packages.size(), g_mounted_mod_dbs.size(),
                 g_upe_audits.size(), g_hook_collisions, g_mem_status.used_va_mb, g_mem_status.total_va_mb,
                 g_mem_status.free_va_mb, g_mem_status.largest_free_block_mb, (unsigned)g_mem_status.laa_enabled,
                 (unsigned long long)lim.accepted_packets, (unsigned long long)lim.accepted_bytes,
                 (unsigned long long)lim.dropped_packets, g_diag_rpc_sent, g_diag_rpc_recv,
                 g_blob_mem_cache.entries.size(), g_world_objects.total_count(), g_sidecars.total_count(),
                 g_sync_auth_drops);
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
    snap.mismatch_policy = (int)effective_policy_locked();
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
        const char* core_tr = i18n::tr(key.c_str());
        if (core_tr && *core_tr)
            return core_tr;
        return key;
    };

    snap.entries.reserve(g_mods.size());
    for (const auto& m : g_mods) {
        ModUiEntry e;
        e.id = m->manifest.id;
        e.name = m->manifest.name;
        e.version = (m->is_package_entry && m->manifest.version == "1.0.0") ? std::string() : m->manifest.version;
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
                // On Host or for active loaded mods, show every connected peer; for locally unloaded
                // mods on Guest, still check whether Host requires this mod!
                if (!m->loaded) {
                    if (!peer_is_host_from_guest)
                        continue;
                }
                ModPeerEntry pe;
                pe.peer_name = p.name;
                if (rit == g_peer_reports.end()) {
                    if (!m->loaded)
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
                            const bool req_tier = (std::max(m->manifest.tier, d.tier) == ModTier::GameplaySync);
                            const bool strict_block = req_tier && (snap.mismatch_policy == kPolicyStrict);
                            switch (eff) {
                            case PeerModStatus::Matched:
                                pe.status_code = kPeerOk;
                                pe.mismatch_kind = PeerMismatchKind::None;
                                pe.detail = p.name + ": OK";
                                break;
                            case PeerModStatus::ClientOnly:
                                pe.status_code = kPeerOptional;
                                pe.mismatch_kind = PeerMismatchKind::None;
                                pe.detail = p.name + ": Client-Only";
                                break;
                            case PeerModStatus::Missing:
                                pe.status_code = req_tier ? kPeerMissing : kPeerOptional;
                                pe.mismatch_kind = PeerMismatchKind::PeerMissing;
                                pe.blocking = strict_block;
                                pe.detail = p.name + ": Missing";
                                if (req_tier)
                                    any_peer_mismatch = true;
                                break;
                            case PeerModStatus::Extra:
                                pe.version_note = remote_ver.empty() ? std::string() : ("v" + remote_ver);
                                if (peer_is_host_from_guest) {
                                    // Host has this mod and local Guest does not (e.g. locally unloaded/disabled).
                                    pe.status_code = req_tier ? kPeerMissing : kPeerOptional;
                                    pe.mismatch_kind = PeerMismatchKind::LocalMissing;
                                    pe.detail = p.name + ": Required" +
                                                (pe.version_note.empty() ? "" : (" " + pe.version_note));
                                } else {
                                    pe.status_code = req_tier ? kPeerMismatch : kPeerOptional;
                                    pe.mismatch_kind = PeerMismatchKind::PeerExtra;
                                    pe.detail = p.name + ": Extra" +
                                                (pe.version_note.empty() ? "" : (" " + pe.version_note));
                                }
                                pe.blocking = strict_block;
                                if (req_tier)
                                    any_peer_mismatch = true;
                                break;
                            case PeerModStatus::VersionMismatch:
                                pe.status_code = kPeerMismatch;
                                pe.mismatch_kind = PeerMismatchKind::VersionDiff;
                                pe.blocking = strict_block;
                                pe.version_note = remote_ver.empty() ? std::string() : ("v" + remote_ver);
                                pe.detail = p.name + ": " + (pe.version_note.empty() ? "Version mismatch" : pe.version_note);
                                any_peer_mismatch = true;
                                break;
                            case PeerModStatus::HashMismatch:
                                pe.status_code = kPeerMismatch;
                                pe.mismatch_kind = PeerMismatchKind::HashDiff;
                                pe.blocking = strict_block;
                                pe.version_note = "hash";
                                pe.detail = p.name + ": Hash mismatch";
                                any_peer_mismatch = true;
                                break;
                            }
                            break;
                        }
                    }
                    if (!found_d) {
                        if (!m->loaded)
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

    // V3-B-02: On Host, synthesize read-only rows for Guest-only PeerModStatus::Extra mods so Strict-blocked
    // or Warn-flagged extra GameplaySync mods on guests appear visibly in Host's Mods list and increment issue_count.
    if (in_sess && is_host) {
        std::map<std::string, size_t> synth_idx;
        for (const auto& p : players) {
            if (p.id == 0u)
                continue;
            auto rit = g_peer_reports.find(p.id);
            if (rit == g_peer_reports.end())
                continue;
            for (const auto& d : rit->second.entries) {
                if (d.status != PeerModStatus::Extra)
                    continue;
                if (find_mod_by_id_locked(d.id) != nullptr)
                    continue;
                const bool req_tier = (d.tier == ModTier::GameplaySync);
                const bool raw_pkg = (d.kind == ModKind::Package && d.id.rfind("pkg.", 0) == 0);
                const std::string disp_ver = (raw_pkg && d.peer_version == "1.0.0") ? std::string() : d.peer_version;
                ModPeerEntry pe;
                pe.peer_name = p.name;
                pe.status_code = req_tier ? kPeerMismatch : kPeerOptional;
                pe.mismatch_kind = PeerMismatchKind::PeerExtra;
                pe.blocking = (req_tier && snap.mismatch_policy == kPolicyStrict);
                pe.version_note = disp_ver.empty() ? std::string() : ("v" + disp_ver);
                pe.detail = p.name + ": Extra" + (pe.version_note.empty() ? "" : (" " + pe.version_note));
                auto sit = synth_idx.find(d.id);
                if (sit != synth_idx.end()) {
                    auto& existing = snap.entries[sit->second];
                    if (req_tier) {
                        existing.tier = (int)ModTier::GameplaySync;
                        existing.status = ModRowStatus::Mismatch;
                    }
                    existing.peers.push_back(std::move(pe));
                } else {
                    ModUiEntry e;
                    e.id = d.id;
                    e.name = d.id;
                    e.version = disp_ver;
                    if (d.kind == ModKind::Package)
                        e.kind = kModKindPackage;
                    else if (d.kind == ModKind::ExternalLoader)
                        e.kind = kModKindExternal;
                    else
                        e.kind = kModKindSdk;
                    e.tier = (int)d.tier;
                    e.status = req_tier ? ModRowStatus::Mismatch : ModRowStatus::ClientOnly;
                    e.enabled = false;
                    e.toggleable = false;
                    e.restart_needed = false;
                    e.hash_short = hash64_short(d.peer_hash64);
                    e.path_hint = i18n::tr("Peer mod (not installed on host)");
                    e.peers.push_back(std::move(pe));
                    synth_idx[d.id] = snap.entries.size();
                    snap.entries.push_back(std::move(e));
                }
            }
        }
    }

    // P1-3 + V3-B-03: On Guest, synthesize missing-from-local Host mods into ui_snapshot():
    // GameplaySync mods surface as ModRowStatus::Mismatch (Required), while AssetCompat/Optional mods
    // surface calmly as non-blocking Optional/ClientOnly (never falsely claiming Required or Strict block!).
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
                const bool req_tier = (d.tier == ModTier::GameplaySync);
                const bool raw_pkg = (d.kind == ModKind::Package && d.id.rfind("pkg.", 0) == 0);
                ModUiEntry e;
                e.id = d.id;
                e.name = d.id;
                e.version = (raw_pkg && d.host_version == "1.0.0") ? std::string() : d.host_version;
                if (d.kind == ModKind::Package)
                    e.kind = kModKindPackage;
                else if (d.kind == ModKind::ExternalLoader)
                    e.kind = kModKindExternal;
                else
                    e.kind = kModKindSdk;
                e.tier = (int)d.tier;
                e.status = req_tier ? ModRowStatus::Mismatch : ModRowStatus::ClientOnly;
                e.enabled = false;
                e.toggleable = false;
                e.restart_needed = false;
                e.hash_short = hash64_short(d.host_hash64);
                e.path_hint = i18n::tr("Host mod (not installed locally)");
                // Leave conflict_reason empty so build_mismatch_summary() renders exact localized direction + policy!
                ModPeerEntry pe;
                pe.peer_name = host_name;
                pe.status_code = req_tier ? kPeerMissing : kPeerOptional;
                pe.mismatch_kind = PeerMismatchKind::LocalMissing;
                pe.blocking = (req_tier && snap.mismatch_policy == kPolicyStrict);
                pe.version_note = e.version.empty() ? std::string() : ("v" + e.version);
                pe.detail = host_name + (req_tier ? ": Required" : ": Optional") +
                            (pe.version_note.empty() ? "" : (" " + pe.version_note));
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
    mod->restart_needed = (mod->enabled != mod->loaded) || mod->disk_update_pending;
    persist_disabled_ids_locked();
    // V3-B-05: return accurate post-toggle status (never claim "Loaded" when restart_needed is true!).
    const std::string& disp = mod->manifest.name.empty() ? mod->manifest.id : mod->manifest.name;
    if (mod->restart_needed)
        err = disp + ": " +
              (enable ? i18n::tr("Enabled for next launch (restart required)")
                      : i18n::tr("Disabled for next launch (restart required)"));
    else
        err = disp + ": " + (enable ? i18n::tr("Loaded") : i18n::tr("Off"));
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

bool ui_copy_modlist(std::string* out_text)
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
                    ui_mem, i18n::tr("32-bit VA"), i18n::tr("GB"), i18n::tr("4GB OK"), i18n::tr("NO 4GB PATCH!"),
                    i18n::tr("LOW VA"), i18n::tr("CRITICAL VA!")) +
                "\n";
    }
    if (out_text)
        *out_text = text;
    bool copied = false;
    std::wstring wtext = widen_utf8(text);
    if (!wtext.empty() && OpenClipboard(nullptr)) {
        EmptyClipboard();
        size_t bytes = (wtext.size() + 1u) * sizeof(wchar_t);
        HGLOBAL hmem = GlobalAlloc(GMEM_MOVEABLE, bytes);
        if (hmem) {
            void* ptr = GlobalLock(hmem);
            if (ptr) {
                memcpy(ptr, wtext.c_str(), bytes);
                GlobalUnlock(hmem);
                if (SetClipboardData(CF_UNICODETEXT, hmem)) {
                    copied = true;
                } else {
                    GlobalFree(hmem);
                }
            } else {
                GlobalFree(hmem);
            }
        }
        CloseClipboard();
    }
    return copied;
}

bool ui_open_folder()
{
    std::wstring dir = coop_mods_dir_w();
    if (dir.empty())
        return false;
    if (!CreateDirectoryW(dir.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
        return false;
    HINSTANCE rc = ShellExecuteW(nullptr, L"explore", dir.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(rc) > 32;
}

} // namespace modsdk
