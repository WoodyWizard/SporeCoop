// SporeCoop CompatHub - Native 32-bit SDK v1.1 Entry Point & Orchestrator
//
// 100% standalone SDK DLL (ZERO mods/coop/* includes). Links only Win32 system libs.
// Scans installed DBPF packages + loaded/directory DLLs against the 103-mod CompatHub catalog,
// raises cooperative SC_LIMIT_* caps on demand, activates only matched modular runtime shims,
// exchanges active gameplay slugs across peers, and stays 100% zero-overhead when vanilla.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "compathub_catalog.h"
#include "compathub_shims.h"

// Internal cross-TU helpers exposed by compathub_shim_sporeeat.cpp.
namespace compathub::shim_sporeeat {
bool set_dir_override_utf8(CompatHubRuntime& rt, const char* path_utf8);
void on_peer_leave(CompatHubRuntime& rt, uint32_t peer_id);
void announce_known_sheets_to_peer(CompatHubRuntime& rt, uint32_t peer_id);
bool sync_now(CompatHubRuntime& rt, uint32_t probe_instance, std::string& out_report);
bool run_selftest(CompatHubRuntime& rt, std::string& out_report);
} // namespace compathub::shim_sporeeat

namespace {

using namespace compathub;

struct HubContext {
    CompatHubRuntime rt{};

    // Lightweight lifecycle/cheat hooks (always cheap; SC_HOOK_TICK registered ONLY when needed).
    ScHookHandle h_session_start = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_session_end   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_world_enter   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_world_change  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_stage_change  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_player_join   = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_player_leave  = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_tick          = SC_HOOK_HANDLE_INVALID;
    ScHookHandle h_cheat_cmd     = SC_HOOK_HANDLE_INVALID;
    ScSubHandle  sub_active_slugs = SC_SUB_HANDLE_INVALID;

    uint32_t last_pkg_count = 0u;
    uint64_t last_native_fp = 0ull;
    double   last_native_watch_sec = -10.0;
    uint32_t effective_limits[SC_LIMIT_COUNT] = {};
    std::string active_slugs_csv;
    std::string last_selftest = "NONE";
    std::unordered_map<uint32_t, std::string> peer_slug_csv;
    std::unordered_map<uint32_t, std::string> peer_last_alert;
};

constexpr double   kNativeWatchIntervalSec = 0.5;
constexpr uint64_t kFpFnvOffsetBasis64     = 14695981039346656037ull;
constexpr uint64_t kFpFnvPrime64           = 1099511628211ull;

void scan_and_apply(CompatHubRuntime& rt);

HubContext        g_hub;
ScModInfo         g_mod_info{};
std::atomic<bool> g_hub_alive{false};
std::mutex        g_diag_mu;
std::string       g_diag_buf;

// -------------------------------------------------------------------------
// String & Win32 Path Helpers
// -------------------------------------------------------------------------

std::string wide_to_utf8(const wchar_t* w)
{
    if (!w || !*w)
        return {};
    int need = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
    if (need <= 1)
        return {};
    std::string out(static_cast<size_t>(need - 1), '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, -1, out.data(), need, nullptr, nullptr);
    return out;
}

std::string ascii_lower(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (c >= 'A' && c <= 'Z')
            out.push_back(static_cast<char>(c - 'A' + 'a'));
        else
            out.push_back(c);
    }
    return out;
}

std::string trim_ascii(std::string_view sv)
{
    size_t a = 0u;
    while (a < sv.size() && (sv[a] == ' ' || sv[a] == '\t' || sv[a] == '\r' || sv[a] == '\n'))
        ++a;
    size_t b = sv.size();
    while (b > a && (sv[b - 1u] == ' ' || sv[b - 1u] == '\t' || sv[b - 1u] == '\r' || sv[b - 1u] == '\n'))
        --b;
    return std::string(sv.substr(a, b - a));
}

bool is_core_ignored_binary(const std::string& lower_name)
{
    return lower_name == "sporeapp.exe" ||
           lower_name == "sporekit.dll" ||
           lower_name == "coop.dll" ||
           lower_name == "compathub.dll" ||
           lower_name == "steam_api.dll" ||
           lower_name == "steam_api_orig.dll" ||
           lower_name == "hello_coop_mod.dll";
}

std::wstring get_exe_dir_w()
{
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetModuleFileNameW(nullptr, buf, MAX_PATH);
    if (n == 0u || n >= MAX_PATH)
        return {};
    std::wstring path(buf, n);
    size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos)
        return {};
    return path.substr(0u, slash);
}

std::wstring get_windows_dir_lower_w()
{
    wchar_t buf[MAX_PATH] = {};
    UINT n = GetWindowsDirectoryW(buf, MAX_PATH);
    if (n == 0u || n >= MAX_PATH)
        return {};
    std::wstring w(buf, n);
    for (wchar_t& c : w) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
        else if (c == L'/')
            c = L'\\';
    }
    if (!w.empty() && w.back() != L'\\')
        w.push_back(L'\\');
    return w;
}

bool is_under_windows_dir(const wchar_t* exe_path, const std::wstring& win_dir_lo)
{
    if (!exe_path || !*exe_path || win_dir_lo.empty())
        return false;
    std::wstring p(exe_path);
    for (wchar_t& c : p) {
        if (c >= L'A' && c <= L'Z')
            c = static_cast<wchar_t>(c - L'A' + L'a');
        else if (c == L'/')
            c = L'\\';
    }
    return p.size() >= win_dir_lo.size() && p.compare(0u, win_dir_lo.size(), win_dir_lo) == 0;
}

// -------------------------------------------------------------------------
// Session Snapshot, Inventory Scanner & Shim Coordinator
// -------------------------------------------------------------------------

void refresh_session_snapshot(CompatHubRuntime& rt)
{
    if (!rt.ready())
        return;
    ScSessionInfo si{};
    si.struct_size = static_cast<uint32_t>(sizeof(si));
    if (SC_SDK_HAS(rt.api, get_session_info) && rt.api->get_session_info(&si) == SC_OK) {
        rt.in_session = (si.in_session != 0u);
        rt.is_host = (si.role == SC_ROLE_HOST);
        rt.is_solo = (si.role == SC_ROLE_SOLO);
        rt.local_peer_id = si.local_peer_id;
        rt.current_stage = si.stage;
        rt.current_world_id = si.world_id;
        rt.current_world_name = si.world_name;
    } else {
        rt.is_host = SC_SDK_HAS(rt.api, is_host) && rt.api->is_host() != 0u;
        rt.is_solo = !SC_SDK_HAS(rt.api, is_solo) || rt.api->is_solo() != 0u;
        rt.in_session = !rt.is_solo;
        rt.current_stage = SC_SDK_HAS(rt.api, current_stage) ? rt.api->current_stage() : SC_STAGE_NONE;
    }
}

void update_hud(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, ui_hud_set_line))
        return;
    if (!rt.opts.enabled || rt.summary.matched.empty()) {
        rt.api->ui_hud_set_line(rt.self, "compathub_status", nullptr, 0u);
        return;
    }
    const std::string line = "CompatHub: " + format_active_summary(rt.summary, 4u);
    rt.api->ui_hud_set_line(rt.self, "compathub_status", line.c_str(), 0xFF9AE6FFu);
}

void rebuild_diag_string()
{
    CompatHubRuntime& rt = g_hub.rt;
    char head[448] = {};
    std::snprintf(
        head, sizeof(head),
        "catalog=%zu matched=%zu shims=0x%X enabled=%u yielded=%zu "
        "limits=cities:%u,colonies:%u,nests:%u,pack:%u,tribe:%u,gaprops:%u,gatext:%u,pradius:%u,spices:%u "
        "selftest=%s",
        kCatalogCountTotal,
        rt.summary.matched.size(),
        static_cast<unsigned>(rt.summary.active_shims),
        rt.opts.enabled ? 1u : 0u,
        rt.summary.yielded.size(),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_CITIES]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_COLONIES]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_NESTS]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_PACK_SIZE]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_TRIBE_POP]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_GA_PROPS]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_GA_TEXT_BYTES]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE]),
        static_cast<unsigned>(g_hub.effective_limits[SC_LIMIT_CUSTOM_SPICES]),
        g_hub.last_selftest.c_str());

    std::string tmp = head;
    if (rt.summary.yielded_shims != 0u) {
        char ybuf[32] = {};
        std::snprintf(ybuf, sizeof(ybuf), " yshims=0x%X", static_cast<unsigned>(rt.summary.yielded_shims));
        tmp += ybuf;
    }
    if (!rt.summary.yielded.empty()) {
        tmp += " yield_map=";
        size_t shown = 0u;
        for (const auto& y : rt.summary.yielded) {
            if (!y.profile || !y.profile->slug)
                continue;
            if (shown > 0u)
                tmp.push_back(',');
            tmp += y.profile->slug;
            tmp += "->";
            tmp += y.native_mod_id;
            tmp.push_back('(');
            tmp += y.reason;
            tmp.push_back(')');
            if (++shown >= 12u)
                break;
        }
    }
    if (!g_hub.active_slugs_csv.empty()) {
        tmp += " slugs=";
        tmp += g_hub.active_slugs_csv;
    }
    if (!rt.summary.matched.empty()) {
        tmp += " mods=";
        size_t shown = 0u;
        for (const auto& m : rt.summary.matched) {
            if (!m.profile || !m.profile->slug)
                continue;
            if (shown > 0u)
                tmp.push_back(',');
            tmp += m.profile->slug;
            if (++shown >= 12u)
                break;
        }
    }
    if (!rt.diag_sporeeat.empty()) {
        tmp += " se(";
        tmp += rt.diag_sporeeat;
        tmp.push_back(')');
    }
    if (!rt.diag_editor.empty()) {
        tmp += " ed(";
        tmp += rt.diag_editor;
        tmp.push_back(')');
    }
    if (!rt.diag_stages.empty()) {
        tmp += " st(";
        tmp += rt.diag_stages;
        tmp.push_back(')');
    }
    if (!rt.diag_d3d_sys.empty()) {
        tmp += " sys(";
        tmp += rt.diag_d3d_sys;
        tmp.push_back(')');
    }
    {
        std::lock_guard<std::mutex> lk(g_diag_mu);
        g_diag_buf.swap(tmp);
    }
}

std::string snapshot_diag_string()
{
    std::lock_guard<std::mutex> lk(g_diag_mu);
    return g_diag_buf;
}

const char* SC_CDECL on_diag_context(void* /*user*/)
{
    if (!g_hub_alive.load(std::memory_order_acquire))
        return nullptr;
    thread_local std::string tls_snap;
    {
        std::lock_guard<std::mutex> lk(g_diag_mu);
        tls_snap = g_diag_buf;
    }
    return tls_snap.empty() ? nullptr : tls_snap.c_str();
}

void apply_limits(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, limit_guard_request))
        return;
    for (uint32_t k = 0u; k < static_cast<uint32_t>(SC_LIMIT_COUNT); ++k) {
        const uint32_t req = (rt.opts.enabled && rt.opts.auto_limits) ? rt.summary.effective_limits[k] : 0u;
        uint32_t eff = 0u;
        rt.api->limit_guard_request(rt.self, static_cast<ScLimitKind>(k), req, &eff);
        g_hub.effective_limits[k] = eff;
    }
}

uint64_t fp_mix_byte(uint64_t h, uint8_t b) noexcept
{
    h ^= static_cast<uint64_t>(b);
    h *= kFpFnvPrime64;
    return h;
}

uint64_t fp_mix_u32(uint64_t h, uint32_t v) noexcept
{
    h = fp_mix_byte(h, static_cast<uint8_t>(v & 0xFFu));
    h = fp_mix_byte(h, static_cast<uint8_t>((v >> 8) & 0xFFu));
    h = fp_mix_byte(h, static_cast<uint8_t>((v >> 16) & 0xFFu));
    h = fp_mix_byte(h, static_cast<uint8_t>((v >> 24) & 0xFFu));
    return h;
}

uint64_t fp_mix_u64(uint64_t h, uint64_t v) noexcept
{
    h = fp_mix_u32(h, static_cast<uint32_t>(v & 0xFFFFFFFFull));
    h = fp_mix_u32(h, static_cast<uint32_t>((v >> 32) & 0xFFFFFFFFull));
    return h;
}

uint64_t fp_mix_str(uint64_t h, const char* s) noexcept
{
    if (s) {
        while (*s) {
            h = fp_mix_byte(h, static_cast<uint8_t>(*s));
            ++s;
        }
    }
    return fp_mix_byte(h, 0u);
}

uint64_t compute_native_mod_fingerprint(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, get_mod_count) || !SC_SDK_HAS(rt.api, get_mod_at))
        return 0ull;

    uint64_t h = kFpFnvOffsetBasis64;
    const uint32_t count = rt.api->get_mod_count();
    h = fp_mix_u32(h, count);

    for (uint32_t i = 0u; i < count; ++i) {
        ScModQueryInfo q{};
        q.struct_size = static_cast<uint32_t>(sizeof(q));
        if (rt.api->get_mod_at(i, &q) != SC_OK)
            continue;
        if (q.kind == SC_MOD_KIND_PACKAGE)
            continue;
        h = fp_mix_str(h, q.id);
        h = fp_mix_str(h, q.name);
        h = fp_mix_u32(h, q.kind);
        h = fp_mix_byte(h, q.enabled);
        h = fp_mix_byte(h, q.loaded);
        h = fp_mix_u64(h, q.content_hash64);
    }

    if (SC_SDK_HAS(rt.api, find_mod)) {
        auto mix_claim_probe = [&](const std::string& claim_name) {
            const std::string query = "@claim:" + claim_name;
            ScModQueryInfo q{};
            q.struct_size = static_cast<uint32_t>(sizeof(q));
            const bool found = (rt.api->find_mod(query.c_str(), &q) == SC_OK);
            h = fp_mix_str(h, claim_name.c_str());
            h = fp_mix_byte(h, found ? 1u : 0u);
            if (found)
                h = fp_mix_str(h, q.id);
        };

        mix_claim_probe("compathub.yield.all");
        mix_claim_probe("compathub.yield.*");

        for (const auto& mm : rt.summary.matched) {
            if (!mm.profile || !mm.profile->slug || mm.profile->slug[0] == '\0')
                continue;
            const std::string slug = mm.profile->slug;
            mix_claim_probe("compathub.yield." + slug);
            mix_claim_probe("compathub.native." + slug);
        }
        for (const auto& ym : rt.summary.yielded) {
            if (!ym.profile || !ym.profile->slug || ym.profile->slug[0] == '\0')
                continue;
            const std::string slug = ym.profile->slug;
            mix_claim_probe("compathub.yield." + slug);
            mix_claim_probe("compathub.native." + slug);
        }

        size_t spec_count = 0u;
        const SubsystemClaimSpec* specs = subsystem_claim_specs(&spec_count);
        for (size_t i = 0u; i < spec_count; ++i)
            mix_claim_probe(specs[i].claim);
    }

    return (h == 0ull) ? 1ull : h;
}

bool check_native_mod_watch(CompatHubRuntime& rt)
{
    if (!rt.ready() || !rt.opts.enabled)
        return false;
    const uint64_t fp = compute_native_mod_fingerprint(rt);
    if (fp == g_hub.last_native_fp)
        return false;
    scan_and_apply(rt);
    return true;
}

ScHookResult SC_CDECL on_tick(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g_hub_alive.load(std::memory_order_acquire) || !g_hub.rt.opts.enabled || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvTick*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvTick))
        return SC_HOOK_CONTINUE;

    // Hot-yield watch: check every 0.5s for late-loading ModAPI bridges or unloaded SDK mods
    // whenever any catalog profile is active or yielded (0 overhead when pure vanilla).
    if (!g_hub.rt.summary.matched.empty() || !g_hub.rt.summary.yielded.empty()) {
        if (ev->now_seconds - g_hub.last_native_watch_sec >= kNativeWatchIntervalSec) {
            g_hub.last_native_watch_sec = ev->now_seconds;
            check_native_mod_watch(g_hub.rt);
        }
    }

    shim_sporeeat::on_tick(g_hub.rt, ev->now_seconds, ev->dt_seconds);
    shim_editor::on_tick(g_hub.rt, ev->now_seconds, ev->dt_seconds);
    shim_stages::on_tick(g_hub.rt, ev->now_seconds, ev->dt_seconds);
    shim_d3d_sys::on_tick(g_hub.rt, ev->now_seconds, ev->dt_seconds);
    return SC_HOOK_CONTINUE;
}

void update_tick_hook(CompatHubRuntime& rt)
{
    // Zero-overhead idle: register SC_HOOK_TICK ONLY when matched > 0 || yielded > 0
    // (for 0.5s native-mod hot-yield watch and periodic shim polling). Pure vanilla
    // (matched == 0 && yielded == 0) keeps h_tick UNREGISTERED (0 per-frame overhead).
    const bool has_profiles = !rt.summary.matched.empty() || !rt.summary.yielded.empty();
    const bool want_tick = rt.opts.enabled &&
                           (has_profiles ||
                            (has_shim(rt.summary, SHIM_SPOREEAT) && rt.opts.sporeeat_spainter_dds) ||
                            (has_shim(rt.summary, SHIM_MEM_LAA_WARN) && rt.opts.laa_warn));
    if (want_tick) {
        if (g_hub.h_tick == SC_HOOK_HANDLE_INVALID)
            g_hub.h_tick = rt.add_hook(SC_HOOK_TICK, kCompatHubFallbackPriority, &on_tick);
    } else {
        rt.remove_hook(g_hub.h_tick);
    }
}

void publish_active_slugs(CompatHubRuntime& rt)
{
    g_hub.active_slugs_csv = serialize_active_slugs(rt.summary);
    if (!rt.opts.enabled)
        g_hub.active_slugs_csv.clear();

    if (rt.in_session && rt.is_host && SC_SDK_HAS(rt.api, sync_kv_set)) {
        rt.api->sync_kv_set(rt.self, "active_slugs",
                            g_hub.active_slugs_csv.empty() ? nullptr : g_hub.active_slugs_csv.data(),
                            static_cast<uint32_t>(g_hub.active_slugs_csv.size()));
    }
    if (rt.in_session) {
        const void* ptr = g_hub.active_slugs_csv.empty() ? nullptr : g_hub.active_slugs_csv.data();
        const uint32_t len = static_cast<uint32_t>(g_hub.active_slugs_csv.size());
        if (rt.is_host)
            rt.broadcast(OP_ACTIVE_SLUGS, ptr, len, SC_NET_SEND_RELIABLE);
        else
            rt.send_to_host(OP_ACTIVE_SLUGS, ptr, len, SC_NET_SEND_RELIABLE);
    }
}

void apply_all_shims(CompatHubRuntime& rt)
{
    apply_limits(rt);
    shim_sporeeat::apply_matches(rt, rt.summary);
    shim_editor::apply_matches(rt, rt.summary);
    shim_stages::apply_matches(rt, rt.summary);
    shim_d3d_sys::apply_matches(rt, rt.summary);
    update_tick_hook(rt);
    update_hud(rt);
    publish_active_slugs(rt);
    rebuild_diag_string();
}

void collect_inventory(CompatHubRuntime& rt, std::vector<DetectedItem>& out_items)
{
    out_items.clear();
    std::unordered_set<std::string> seen;

    auto add_item = [&](const std::string& filename, bool is_dll, uint32_t pkg_source) {
        if (filename.empty())
            return;
        const std::string lo = ascii_lower(filename);
        if (is_core_ignored_binary(lo))
            return;
        const std::string key = (is_dll ? "d:" : "p:") + lo;
        if (!seen.insert(key).second)
            return;
        out_items.push_back(DetectedItem{filename, is_dll, pkg_source});
    };

    // 1. Enumerate all DBPF packages discovered by SporeCoop (Data, DataEP1, mLibs, coop_mods, AppData).
    if (rt.ready() && SC_SDK_HAS(rt.api, dbpf_package_count) && SC_SDK_HAS(rt.api, dbpf_package_info)) {
        const uint32_t count = rt.api->dbpf_package_count();
        g_hub.last_pkg_count = count;
        for (uint32_t i = 0u; i < count; ++i) {
            ScPackageInfo pi{};
            pi.struct_size = static_cast<uint32_t>(sizeof(pi));
            if (rt.api->dbpf_package_info(i, &pi) == SC_OK && pi.enabled != 0u && pi.filename[0] != '\0')
                add_item(pi.filename, false, pi.source);
        }
    }

    // 2. Enumerate loaded non-system DLLs via CreateToolhelp32Snapshot (standard kernel32).
    const std::wstring win_dir_lo = get_windows_dir_lower_w();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPMODULE, GetCurrentProcessId());
    if (snap != INVALID_HANDLE_VALUE) {
        MODULEENTRY32W me{};
        me.dwSize = static_cast<DWORD>(sizeof(me));
        if (Module32FirstW(snap, &me)) {
            do {
                if (is_under_windows_dir(me.szExePath, win_dir_lo))
                    continue;
                const std::string name = wide_to_utf8(me.szModule);
                const std::string lo = ascii_lower(name);
                if (lo.size() > 4u && lo.compare(lo.size() - 4u, 4u, ".dll") == 0) {
                    std::string full_lo = ascii_lower(wide_to_utf8(me.szExePath));
                    for (char& ch : full_lo) {
                        if (ch == '\\')
                            ch = '/';
                    }
                    if (full_lo.find("/ribosome/plugins/") != std::string::npos)
                        add_item("ribosome/plugins/" + name, true, 0u);
                    else
                        add_item(name, true, 0u);
                }
            } while (Module32NextW(snap, &me));
        }
        CloseHandle(snap);
    }

    // Also probe GetModuleHandleA for well-known ecosystem mod DLLs in case of delayed/custom load.
    static constexpr const char* kKnownModDlls[] = {
        "SporeEat.dll", "EatDepth.dll", "SporeAutoSave.dll", "Ribosome.dll",
        "DarkInjection.dll", "AdvancedCreaturePaint.dll", "InfinitePartScaling.dll",
        "SporeCrashFix.dll", "SmoothFramerate.dll", "MultipleSaveFiles.dll",
        "EnhancedColorPicker.dll", "UniversalPropertyEnhancer.dll", "MolecularStage.dll"
    };
    for (const char* dll_name : kKnownModDlls) {
        if (GetModuleHandleA(dll_name) != nullptr)
            add_item(dll_name, true, 0u);
    }

    // 3. Scan mod DLL directories (SporebinEP1\mLibs, ModLibs, CoreLibs, ribosome, ribosome\plugins, ProgramData ModAPI mLibs, EXTRA_DIR).
    auto scan_dir = [&](const std::wstring& dir, const wchar_t* mask, bool is_dll, uint32_t pkg_src,
                        const std::string& item_prefix = {}) {
        if (dir.empty())
            return;
        WIN32_FIND_DATAW fd{};
        HANDLE fh = FindFirstFileW((dir + L"\\" + mask).c_str(), &fd);
        if (fh == INVALID_HANDLE_VALUE)
            return;
        size_t scanned = 0u;
        do {
            if (++scanned > 512u)
                break;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            const std::string fname = wide_to_utf8(fd.cFileName);
            if (!fname.empty())
                add_item(item_prefix.empty() ? fname : (item_prefix + fname), is_dll, pkg_src);
        } while (FindNextFileW(fh, &fd));
        FindClose(fh);
    };

    const std::wstring exe_dir = get_exe_dir_w();
    if (!exe_dir.empty()) {
        scan_dir(exe_dir + L"\\mLibs",            L"*.dll", true, 0u);
        scan_dir(exe_dir + L"\\ModLibs",          L"*.dll", true, 0u);
        scan_dir(exe_dir + L"\\CoreLibs",         L"*.dll", true, 0u);
        scan_dir(exe_dir + L"\\ribosome",         L"*.dll", true, 0u);
        scan_dir(exe_dir + L"\\ribosome\\plugins", L"*.dll", true, 0u, "ribosome/plugins/");
    }

    wchar_t prog_data[MAX_PATH] = {};
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_COMMON_APPDATA, nullptr, 0, prog_data)) && prog_data[0] != L'\0') {
        scan_dir(std::wstring(prog_data) + L"\\Spore ModAPI Launcher Kit\\mLibs", L"*.dll", true, 0u);
    } else {
        wchar_t env_pd[512] = {};
        DWORD pd_n = GetEnvironmentVariableW(L"ProgramData", env_pd, 512u);
        if (pd_n > 0u && pd_n < 512u)
            scan_dir(std::wstring(env_pd, pd_n) + L"\\Spore ModAPI Launcher Kit\\mLibs", L"*.dll", true, 0u);
    }

    wchar_t extra_dir[512] = {};
    DWORD ex_n = GetEnvironmentVariableW(L"SPORECOOP_COMPATHUB_EXTRA_DIR", extra_dir, 512u);
    if (ex_n > 0u && ex_n < 512u) {
        std::wstring ex(extra_dir, ex_n);
        while (!ex.empty() && (ex.back() == L'\\' || ex.back() == L'/'))
            ex.pop_back();
        scan_dir(ex, L"*.dll",     true,  0u);
        scan_dir(ex, L"*.package", false, SC_PKG_SRC_MODAPI);
    }
}

void collect_native_mods(CompatHubRuntime& rt,
                         const MatchSummary& provisional,
                         std::vector<NativeSdkMod>& out_native)
{
    out_native.clear();
    if (!rt.ready() || !SC_SDK_HAS(rt.api, get_mod_count) || !SC_SDK_HAS(rt.api, get_mod_at))
        return;

    std::unordered_map<std::string, size_t> id_to_idx;
    const uint32_t count = rt.api->get_mod_count();
    for (uint32_t i = 0u; i < count; ++i) {
        ScModQueryInfo q{};
        q.struct_size = static_cast<uint32_t>(sizeof(q));
        if (rt.api->get_mod_at(i, &q) != SC_OK || q.id[0] == '\0')
            continue;
        NativeSdkMod nm{};
        nm.id = q.id;
        nm.name = q.name;
        nm.author = q.author;
        nm.kind = q.kind;
        nm.enabled = (q.enabled != 0u);
        nm.loaded = (q.loaded != 0u);
        if (!is_native_sdk_mod(nm))
            continue;
        const std::string id_lo = ascii_lower(nm.id);
        if (id_to_idx.find(id_lo) == id_to_idx.end()) {
            id_to_idx.emplace(id_lo, out_native.size());
            out_native.push_back(std::move(nm));
        }
    }

    // Probe @claim: only when active native SDK mods exist and provisional profiles matched.
    if (out_native.empty() || provisional.matched.empty() || !SC_SDK_HAS(rt.api, find_mod))
        return;

    auto probe_claim = [&](const std::string& claim_name) {
        if (claim_name.empty())
            return;
        const std::string query = "@claim:" + claim_name;
        ScModQueryInfo q{};
        q.struct_size = static_cast<uint32_t>(sizeof(q));
        if (rt.api->find_mod(query.c_str(), &q) != SC_OK || q.id[0] == '\0')
            return;
        auto it = id_to_idx.find(ascii_lower(q.id));
        if (it == id_to_idx.end())
            return;
        auto& claims = out_native[it->second].claims;
        if (std::find(claims.begin(), claims.end(), claim_name) == claims.end())
            claims.push_back(claim_name);
    };

    probe_claim("compathub.yield.all");
    probe_claim("compathub.yield.*");

    for (const auto& mm : provisional.matched) {
        if (!mm.profile || !mm.profile->slug || mm.profile->slug[0] == '\0')
            continue;
        const std::string slug = mm.profile->slug;
        probe_claim("compathub.yield." + slug);
        probe_claim("compathub.native." + slug);
    }

    size_t spec_count = 0u;
    const SubsystemClaimSpec* specs = subsystem_claim_specs(&spec_count);
    for (size_t i = 0u; i < spec_count; ++i) {
        if ((provisional.active_shims & specs[i].shim_flag) != 0u)
            probe_claim(specs[i].claim);
    }
}

void scan_and_apply(CompatHubRuntime& rt)
{
    std::vector<DetectedItem> items;
    collect_inventory(rt, items);

    const MatchSummary provisional = evaluate_inventory(items);
    std::vector<NativeSdkMod> native_mods;
    collect_native_mods(rt, provisional, native_mods);

    rt.summary = native_mods.empty()
                     ? provisional
                     : evaluate_inventory_with_native(items, native_mods);
    g_hub.last_native_fp = compute_native_mod_fingerprint(rt);

    if (SC_SDK_HAS(rt.api, log)) {
        for (const auto& y : rt.summary.yielded) {
            if (!y.profile || !y.profile->slug)
                continue;
            rt.api->log(
                rt.self, SC_LOG_INFO,
                "[compathub] yielding profile '%s' to native SDK mod '%s' (%s)",
                y.profile->slug,
                y.native_mod_id.c_str(),
                y.reason.c_str());
        }
        if (rt.summary.yielded_shims != 0u) {
            rt.api->log(
                rt.self, SC_LOG_INFO,
                "[compathub] yielding subsystem shims 0x%X to native SDK claims",
                static_cast<unsigned>(rt.summary.yielded_shims));
        }
    }

    apply_all_shims(rt);

    if (SC_SDK_HAS(rt.api, log)) {
        rt.api->log(
            rt.self, SC_LOG_INFO,
            "compathub: scanned %zu items -> matched %zu/%zu profiles, yielded %zu (shims=0x%X, yshims=0x%X, gp=%u, pack=%u, client=%u)",
            items.size(),
            rt.summary.matched.size(),
            kCatalogCountTotal,
            rt.summary.yielded.size(),
            static_cast<unsigned>(rt.summary.active_shims),
            static_cast<unsigned>(rt.summary.yielded_shims),
            static_cast<unsigned>(rt.summary.gameplay_count),
            static_cast<unsigned>(rt.summary.content_pack_count),
            static_cast<unsigned>(rt.summary.client_only_count));
    }
}

// -------------------------------------------------------------------------
// Peer Gameplay-Slug Diffing & Net Channel Handler
// -------------------------------------------------------------------------

void compare_peer_slugs(CompatHubRuntime& rt, uint32_t peer_id, const std::string& csv)
{
    g_hub.peer_slug_csv[peer_id] = csv;
    if (!rt.opts.enabled)
        return;

    const std::vector<std::string> remote = parse_active_slugs(csv);
    const PeerDiff diff = diff_gameplay_slugs(rt.summary, remote);
    if (diff.missing_local.empty() && diff.missing_remote.empty())
        return;

    std::string alert = "CompatHub mod mismatch (peer " + std::to_string(peer_id) + "):";
    if (!diff.missing_local.empty()) {
        alert += " missing locally [";
        for (size_t i = 0u; i < diff.missing_local.size() && i < 4u; ++i) {
            if (i > 0u)
                alert += ", ";
            alert += diff.missing_local[i];
        }
        alert += "]";
    }
    if (!diff.missing_remote.empty()) {
        alert += " peer missing [";
        for (size_t i = 0u; i < diff.missing_remote.size() && i < 4u; ++i) {
            if (i > 0u)
                alert += ", ";
            alert += diff.missing_remote[i];
        }
        alert += "]";
    }

    if (g_hub.peer_last_alert[peer_id] != alert) {
        g_hub.peer_last_alert[peer_id] = alert;
        rt.notify(SC_NOTIFY_WARN, alert.c_str());
        rt.log_msg(SC_LOG_WARN, alert.c_str());
    }
}

void SC_CDECL on_net_recv(void* /*user*/, uint32_t from_peer_id, ScChannelId /*channel*/,
                          uint16_t opcode, const uint8_t* data, uint32_t len, uint32_t flags)
{
    if (!g_hub_alive.load(std::memory_order_acquire))
        return;
    CompatHubRuntime& rt = g_hub.rt;

    if (opcode == OP_ACTIVE_SLUGS) {
        std::string csv;
        if (data && len > 0u)
            csv.assign(reinterpret_cast<const char*>(data), len);
        compare_peer_slugs(rt, from_peer_id, csv);
        return;
    }

    if (shim_sporeeat::on_net_message(rt, from_peer_id, opcode, data, len, flags))
        return;
    if (shim_stages::on_net_message(rt, from_peer_id, opcode, data, len, flags))
        return;
    if (shim_editor::on_net_message(rt, from_peer_id, opcode, data, len, flags))
        return;
    shim_d3d_sys::on_net_message(rt, from_peer_id, opcode, data, len, flags);
}

void SC_CDECL on_sync_kv_slugs(void* /*user*/, const char* key, const uint8_t* data,
                               uint32_t len, uint32_t /*seq*/)
{
    if (!g_hub_alive.load(std::memory_order_acquire) || !key || std::strcmp(key, "active_slugs") != 0)
        return;
    if (g_hub.rt.is_host)
        return;
    std::string csv;
    if (data && len > 0u)
        csv.assign(reinterpret_cast<const char*>(data), len);
    compare_peer_slugs(g_hub.rt, SC_PEER_HOST, csv);
}

// -------------------------------------------------------------------------
// Declarative F9 Options (11 Options Matching mods/compathub/mod.json)
// -------------------------------------------------------------------------

void apply_option_value(CompatHubOptions& o, std::string_view key, int32_t val)
{
    if (key == kOptEnabled)                   o.enabled               = (val != 0);
    else if (key == kOptAutoLimits)           o.auto_limits           = (val != 0);
    else if (key == kOptAllowForceSave)       o.allow_force_save      = (val != 0);
    else if (key == kOptAllowNoJoker)         o.allow_no_joker        = (val != 0);
    else if (key == kOptCheatPolicy)          o.cheat_policy          = std::clamp(val, 0, 2);
    else if (key == kOptSporeEatSpainterDds)  o.sporeeat_spainter_dds = (val != 0);
    else if (key == kOptSporeEatPuppetPose)   o.sporeeat_puppet_pose  = (val != 0);
    else if (key == kOptSporeEatWorldObjs)    o.sporeeat_world_objs   = (val != 0);
    else if (key == kOptSporeEatWorldFiles)   o.sporeeat_world_files  = (val != 0);
    else if (key == kOptAutosaveGuard)        o.autosave_guard        = (val != 0);
    else if (key == kOptLaaWarn)              o.laa_warn              = (val != 0);
}

void SC_CDECL on_option_changed(void* /*user*/, const char* key, int32_t new_val)
{
    if (!g_hub_alive.load(std::memory_order_acquire) || !key)
        return;
    const bool was_enabled = g_hub.rt.opts.enabled;
    apply_option_value(g_hub.rt.opts, key, new_val);
    if (!was_enabled && g_hub.rt.opts.enabled && check_native_mod_watch(g_hub.rt))
        return;
    apply_all_shims(g_hub.rt);
}

void register_all_options(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, ui_register_option))
        return;

    auto reg_toggle = [&](const char* key, const char* label, const char* tip, bool host_synced) {
        ScModOptionDef def{};
        def.struct_size = static_cast<uint32_t>(sizeof(def));
        def.kind = SC_OPT_TOGGLE;
        def.key = key;
        def.label = label;
        def.tooltip = tip;
        def.default_val = 1;
        def.min_val = 0;
        def.max_val = 1;
        def.host_synced = host_synced ? 1u : 0u;
        rt.api->ui_register_option(rt.self, &def, &on_option_changed, nullptr, nullptr);
    };

    reg_toggle(kOptEnabled, "Enable CompatHub",
               "Master toggle for CompatHub mod detection, cooperative limit guards, and runtime shims.", false);
    reg_toggle(kOptAutoLimits, "Auto Limit Guards",
               "Automatically request raised SporeCoop limits for detected mods.", true);
    reg_toggle(kOptAllowForceSave, "Allow Force-Saved Creations",
               "Allow Force-Saved, over-complexity, and unbounded-scale creations across peers.", true);
    reg_toggle(kOptAllowNoJoker, "Suppress Joker Lock",
               "Synchronize host No Joker Badge policy so approved console commands do not lock achievements.", true);

    static constexpr const char* kCheatChoices[3] = {"Host Only", "Allow All", "Block All"};
    {
        ScModOptionDef def{};
        def.struct_size = static_cast<uint32_t>(sizeof(def));
        def.kind = SC_OPT_CHOICE;
        def.key = kOptCheatPolicy;
        def.label = "Mod Cheat Policy";
        def.tooltip = "Control who may execute stage-mutating console cheats during a co-op session.";
        def.default_val = CHEAT_POLICY_HOST_ONLY;
        def.min_val = 0;
        def.max_val = 2;
        def.choice_count = 3u;
        def.choice_labels = kCheatChoices;
        def.host_synced = 1u;
        rt.api->ui_register_option(rt.self, &def, &on_option_changed, nullptr, nullptr);
    }

    reg_toggle(kOptSporeEatSpainterDds, "SporeEat Spainter DDS Sync",
               "Synchronize SporeEat terrain paint sheets (dibujos/sheet_*.dds) via SDK v1.1 blobs.", true);
    reg_toggle(kOptSporeEatPuppetPose, "SporeEat Pose Sync",
               "Synchronize SporeEat diving, swimming, and flight puppet poses via 20 Hz puppet-ext.", true);
    reg_toggle(kOptSporeEatWorldObjs, "SporeEat World Objects Sync",
               "Replicate SporeEat Build-mode props, dropped food, and custom fauna via SDK v1.1 world objects.", true);
    reg_toggle(kOptSporeEatWorldFiles, "SporeEat World Files Sync",
               "Mirror SporeEat per-world save files via SDK v1.1 world files.", true);
    reg_toggle(kOptAutosaveGuard, "External Autosave Guard",
               "Pause external autosavers on guests and during host world-sync or stage transitions.", false);
    reg_toggle(kOptLaaWarn, "4GB LAA Memory Warnings",
               "Warn when heavy mods run without the 4GB Large Address Aware patch or when 32-bit VA runs low.", false);

    // Sync persisted values into rt.opts immediately.
    if (SC_SDK_HAS(rt.api, ui_get_option_int)) {
        static constexpr const char* kAllKeys[] = {
            kOptEnabled, kOptAutoLimits, kOptAllowForceSave, kOptAllowNoJoker, kOptCheatPolicy,
            kOptSporeEatSpainterDds, kOptSporeEatPuppetPose, kOptSporeEatWorldObjs,
            kOptSporeEatWorldFiles, kOptAutosaveGuard, kOptLaaWarn
        };
        for (const char* key : kAllKeys) {
            int32_t v = 0;
            if (rt.api->ui_get_option_int(rt.self, key, &v) == SC_OK)
                apply_option_value(rt.opts, key, v);
        }
    }
}

void register_translations(CompatHubRuntime& rt)
{
    if (!rt.ready() || !SC_SDK_HAS(rt.api, i18n_register_string))
        return;
    auto ru = [&](const char* k, const char* v) {
        rt.api->i18n_register_string(rt.self, "ru", k, v);
    };
    ru("Enable CompatHub", "Включить CompatHub");
    ru("Auto Limit Guards", "Авто-расширение лимитов");
    ru("Allow Force-Saved Creations", "Разрешить Force-Save существ");
    ru("Suppress Joker Lock", "Отключить блокировку Джокера");
    ru("Mod Cheat Policy", "Политика читов модов");
    ru("Host Only", "Только хост");
    ru("Allow All", "Разрешить всем");
    ru("Block All", "Запретить всем");
    ru("SporeEat Spainter DDS Sync", "SporeEat: синхр. Spainter DDS");
    ru("SporeEat Pose Sync", "SporeEat: синхр. поз");
    ru("SporeEat World Objects Sync", "SporeEat: синхр. объектов мира");
    ru("SporeEat World Files Sync", "SporeEat: синхр. файлов мира");
    ru("External Autosave Guard", "Защита внешних автосейвов");
    ru("4GB LAA Memory Warnings", "Предупреждения памяти 4GB LAA");
}

// -------------------------------------------------------------------------
// Lifecycle Hook Handlers
// -------------------------------------------------------------------------

void dispatch_session_change(CompatHubRuntime& rt)
{
    refresh_session_snapshot(rt);
    const bool pkg_changed =
        SC_SDK_HAS(rt.api, dbpf_package_count) && rt.api->dbpf_package_count() != g_hub.last_pkg_count;
    const bool native_changed =
        rt.opts.enabled && compute_native_mod_fingerprint(rt) != g_hub.last_native_fp;
    if (pkg_changed || native_changed)
        scan_and_apply(rt);

    shim_sporeeat::on_session_change(rt, rt.in_session, rt.is_host, rt.current_stage, rt.current_world_id);
    shim_editor::on_session_change(rt, rt.in_session, rt.is_host, rt.current_stage, rt.current_world_id);
    shim_stages::on_session_change(rt, rt.in_session, rt.is_host, rt.current_stage, rt.current_world_id);
    shim_d3d_sys::on_session_change(rt, rt.in_session, rt.is_host, rt.current_stage, rt.current_world_id);

    if (rt.in_session) {
        if (rt.opts.enabled)
            publish_active_slugs(rt);
    } else {
        g_hub.peer_slug_csv.clear();
        g_hub.peer_last_alert.clear();
    }
    rebuild_diag_string();
}

ScHookResult SC_CDECL on_lifecycle_event(void* /*user*/, ScHookId hook_id, void* raw_ev)
{
    if (!g_hub_alive.load(std::memory_order_acquire))
        return SC_HOOK_CONTINUE;
    if (hook_id == SC_HOOK_PLAYER_JOIN) {
        refresh_session_snapshot(g_hub.rt);
        if (g_hub.rt.in_session && g_hub.rt.opts.enabled) {
            publish_active_slugs(g_hub.rt);
            if (raw_ev) {
                const auto* ev = static_cast<const ScEvPlayerJoin*>(raw_ev);
                if (ev->struct_size >= sizeof(ScEvPlayerJoin))
                    shim_sporeeat::announce_known_sheets_to_peer(g_hub.rt, ev->peer_id);
            }
        }
        return SC_HOOK_CONTINUE;
    }
    if (hook_id == SC_HOOK_PLAYER_LEAVE) {
        refresh_session_snapshot(g_hub.rt);
        if (raw_ev) {
            const auto* ev = static_cast<const ScEvPlayerLeave*>(raw_ev);
            if (ev->struct_size >= sizeof(ScEvPlayerLeave)) {
                g_hub.peer_slug_csv.erase(ev->peer_id);
                g_hub.peer_last_alert.erase(ev->peer_id);
                shim_sporeeat::on_peer_leave(g_hub.rt, ev->peer_id);
            }
        }
        return SC_HOOK_CONTINUE;
    }
    dispatch_session_change(g_hub.rt);
    return SC_HOOK_CONTINUE;
}

// -------------------------------------------------------------------------
// Cheat Command Console (compathub status|rescan|selftest|sporeeat_*)
// -------------------------------------------------------------------------

bool run_compathub_selftest(CompatHubRuntime& rt, std::string& out_detail)
{
    const auto profiles = all_profiles();
    if (profiles.size() != kCatalogCountTotal) {
        out_detail = "FAIL:catalog_size=" + std::to_string(profiles.size());
        return false;
    }
    if (!is_vanilla_stock_file("spore_game.package") || is_vanilla_stock_file("bp2_data.package")) {
        out_detail = "FAIL:stock_filter";
        return false;
    }

    const std::vector<DetectedItem> probe_items = {
        {"DarkInjection_9r.package", false, SC_PKG_SRC_DATA_EP1},
        {"Civ-Insanity.package", false, SC_PKG_SRC_DATA_EP1},
        {"UnlimitedColoniesOnPlanet.package", false, SC_PKG_SRC_DATA_EP1},
        {"BP2_Data.package", false, SC_PKG_SRC_DATA},
        {"ExpandedVanillaParty_v10.1.package", false, SC_PKG_SRC_DATA_EP1},
        {"SporeEat_Water.package", false, SC_PKG_SRC_MODAPI},
        {"SporeEat_Parts.package", false, SC_PKG_SRC_MODAPI},
    };
    const MatchSummary ms = evaluate_inventory(probe_items);
    if (ms.matched.size() < 5u || !has_shim(ms, SHIM_SPOREEAT) ||
        ms.effective_limits[SC_LIMIT_CITIES] <= 10u ||
        ms.effective_limits[SC_LIMIT_COLONIES] <= 3u ||
        ms.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE] < 800u) {
        out_detail = "FAIL:eval_inventory";
        return false;
    }

    const std::string csv = serialize_active_slugs(ms);
    const auto parsed = parse_active_slugs(csv);
    const PeerDiff same = diff_gameplay_slugs(ms, parsed);
    if (!same.missing_local.empty() || !same.missing_remote.empty()) {
        out_detail = "FAIL:slug_diff";
        return false;
    }

    // Verify native-first auto-yield drops SporeEat shims/limits while preserving other profiles.
    NativeSdkMod sim_se{};
    sim_se.id = "luci.sporeeat";
    sim_se.name = "SporeEat 0.20";
    sim_se.kind = SC_MOD_KIND_MODAPI_BRIDGE;
    sim_se.enabled = true;
    sim_se.loaded = true;
    const MatchSummary ms_yielded = evaluate_inventory_with_native(probe_items, {sim_se});
    if (!has_yielded_slug(ms_yielded, "sporeeat-spainter") ||
        has_matched_slug(ms_yielded, "sporeeat-spainter") ||
        has_shim(ms_yielded, SHIM_SPOREEAT) ||
        ms_yielded.effective_limits[SC_LIMIT_PLANET_RADIUS_SCALE] != 0u ||
        ms_yielded.effective_limits[SC_LIMIT_CITIES] <= 10u) {
        out_detail = "FAIL:native_yield";
        return false;
    }

    std::string se_rep;
    if (!shim_sporeeat::run_selftest(rt, se_rep)) {
        out_detail = "FAIL:sporeeat_" + se_rep;
        return false;
    }

    out_detail = "PASS";
    return true;
}

ScHookResult SC_CDECL on_cheat_command(void* /*user*/, ScHookId /*hook_id*/, void* raw_ev)
{
    if (!g_hub_alive.load(std::memory_order_acquire) || !raw_ev)
        return SC_HOOK_CONTINUE;
    const auto* ev = static_cast<const ScEvCheatCommand*>(raw_ev);
    if (ev->struct_size < sizeof(ScEvCheatCommand) || !ev->command || !*ev->command)
        return SC_HOOK_CONTINUE;

    const std::string cmd_lo = ascii_lower(ev->command);
    std::string sub;
    std::string rest;

    if (cmd_lo == "compathub") {
        const std::string a = trim_ascii(ev->args ? ev->args : "");
        const size_t sp = a.find_first_of(" \t");
        if (sp == std::string::npos) {
            sub = ascii_lower(a);
        } else {
            sub = ascii_lower(a.substr(0u, sp));
            rest = trim_ascii(a.substr(sp + 1u));
        }
    } else if (cmd_lo.rfind("compathub.", 0u) == 0u) {
        sub = cmd_lo.substr(10u);
        rest = trim_ascii(ev->args ? ev->args : "");
    } else {
        return SC_HOOK_CONTINUE;
    }

    CompatHubRuntime& rt = g_hub.rt;
    if (ev->is_remote != 0u) {
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_WARN,
                        "compathub: rejected remote admin command '%s' from peer %u",
                        sub.c_str(), static_cast<unsigned>(ev->peer_id));
        }
        return SC_HOOK_BLOCK;
    }

    if (sub.empty() || sub == "status") {
        rebuild_diag_string();
        const std::string snap = snapshot_diag_string();
        if (SC_SDK_HAS(rt.api, log))
            rt.api->log(rt.self, SC_LOG_INFO, "compathub status: %s", snap.c_str());
        return SC_HOOK_BLOCK;
    }

    if (sub == "rescan") {
        scan_and_apply(rt);
        rebuild_diag_string();
        const std::string snap = snapshot_diag_string();
        if (SC_SDK_HAS(rt.api, log))
            rt.api->log(rt.self, SC_LOG_INFO, "compathub rescan: %s", snap.c_str());
        return SC_HOOK_BLOCK;
    }

    if (sub == "selftest") {
        std::string detail;
        const bool ok = run_compathub_selftest(rt, detail);
        g_hub.last_selftest = detail;
        rebuild_diag_string();
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, ok ? SC_LOG_INFO : SC_LOG_ERROR,
                        "compathub selftest: %s (%s)", ok ? "OK" : "FAIL", detail.c_str());
        }
        return SC_HOOK_BLOCK;
    }

    if (sub == "sporeeat_dir") {
        const bool ok = shim_sporeeat::set_dir_override_utf8(rt, rest.c_str());
        rebuild_diag_string();
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, ok ? SC_LOG_INFO : SC_LOG_WARN,
                        "compathub sporeeat_dir: %s (%s)", ok ? "OK" : "REJECTED", rest.c_str());
        }
        return SC_HOOK_BLOCK;
    }

    if (sub == "sporeeat_sync") {
        std::string report;
        const bool ok = shim_sporeeat::sync_now(rt, 0u, report);
        rebuild_diag_string();
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO, "compathub sporeeat_sync: %s (%s)",
                        ok ? "OK" : "SKIP", report.c_str());
        }
        return SC_HOOK_BLOCK;
    }

    if (sub == "sporeeat_probe") {
        uint32_t key_hex = 0u;
        if (!rest.empty())
            key_hex = static_cast<uint32_t>(std::strtoul(rest.c_str(), nullptr, 16));
        std::string report;
        const bool ok = shim_sporeeat::sync_now(rt, key_hex, report);
        rebuild_diag_string();
        if (SC_SDK_HAS(rt.api, log)) {
            rt.api->log(rt.self, SC_LOG_INFO, "compathub sporeeat_probe 0x%08X: %s (%s)",
                        static_cast<unsigned>(key_hex), ok ? "OK" : "MISS", report.c_str());
        }
        return SC_HOOK_BLOCK;
    }

    if (SC_SDK_HAS(rt.api, log)) {
        rt.api->log(rt.self, SC_LOG_INFO,
                    "compathub: unknown subcommand '%s' (use status|rescan|selftest|sporeeat_sync|sporeeat_probe|sporeeat_dir)",
                    sub.c_str());
    }
    return SC_HOOK_BLOCK;
}

// -------------------------------------------------------------------------
// Full Clean Unload / Teardown
// -------------------------------------------------------------------------

void SC_CDECL compathub_on_unload(void)
{
    g_hub_alive.store(false, std::memory_order_release);
    CompatHubRuntime& rt = g_hub.rt;
    rt.on_diag_dirty = nullptr;

    shim_sporeeat::shutdown(rt);
    shim_editor::shutdown(rt);
    shim_stages::shutdown(rt);
    shim_d3d_sys::shutdown(rt);

    if (rt.ready()) {
        if (SC_SDK_HAS(rt.api, limit_guard_request)) {
            for (uint32_t k = 0u; k < static_cast<uint32_t>(SC_LIMIT_COUNT); ++k)
                rt.api->limit_guard_request(rt.self, static_cast<ScLimitKind>(k), 0u, nullptr);
        }
        if (SC_SDK_HAS(rt.api, ui_hud_set_line))
            rt.api->ui_hud_set_line(rt.self, "compathub_status", nullptr, 0u);
        if (SC_SDK_HAS(rt.api, diag_set_context))
            rt.api->diag_set_context(rt.self, nullptr, nullptr, nullptr);
    }

    if (g_hub.sub_active_slugs != SC_SUB_HANDLE_INVALID) {
        if (SC_SDK_HAS(rt.api, sync_kv_unsubscribe))
            rt.api->sync_kv_unsubscribe(g_hub.sub_active_slugs);
        g_hub.sub_active_slugs = SC_SUB_HANDLE_INVALID;
    }

    if (rt.channel != SC_CHANNEL_ID_INVALID) {
        if (SC_SDK_HAS(rt.api, net_set_handler))
            rt.api->net_set_handler(rt.self, rt.channel, nullptr, nullptr, nullptr);
        if (SC_SDK_HAS(rt.api, net_unregister_channel))
            rt.api->net_unregister_channel(rt.self, rt.channel);
        rt.channel = SC_CHANNEL_ID_INVALID;
    }

    rt.remove_hook(g_hub.h_session_start);
    rt.remove_hook(g_hub.h_session_end);
    rt.remove_hook(g_hub.h_world_enter);
    rt.remove_hook(g_hub.h_world_change);
    rt.remove_hook(g_hub.h_stage_change);
    rt.remove_hook(g_hub.h_player_join);
    rt.remove_hook(g_hub.h_player_leave);
    rt.remove_hook(g_hub.h_tick);
    rt.remove_hook(g_hub.h_cheat_cmd);

    g_hub.peer_slug_csv.clear();
    g_hub.peer_last_alert.clear();
    {
        std::lock_guard<std::mutex> lk(g_diag_mu);
        g_diag_buf.clear();
    }
    g_hub.rt = CompatHubRuntime{};
}

} // namespace

extern "C" SC_MOD_EXPORT const ScModInfo* SC_CDECL sporecoop_mod_main(
    const ScModApi* api, ScModHandle self)
{
    if (!api || self == SC_MOD_HANDLE_INVALID)
        return nullptr;

    g_hub = HubContext{};
    {
        std::lock_guard<std::mutex> lk(g_diag_mu);
        g_diag_buf.clear();
    }
    g_hub.rt.api = api;
    g_hub.rt.self = self;
    g_hub.rt.on_diag_dirty = &rebuild_diag_string;
    g_hub_alive.store(true, std::memory_order_release);

    CompatHubRuntime& rt = g_hub.rt;
    refresh_session_snapshot(rt);

    // Initialize modular shims (zero hot-path hooks registered in init).
    shim_sporeeat::init(rt);
    shim_editor::init(rt);
    shim_stages::init(rt);
    shim_d3d_sys::init(rt);

    // Register translations & all 11 declarative F9 options.
    register_translations(rt);
    register_all_options(rt);

    // Open the "compathub" reliable net channel and subscribe to Host active_slugs sync_kv.
    if (SC_SDK_HAS(api, net_register_channel)) {
        ScChannelId ch = SC_CHANNEL_ID_INVALID;
        if (api->net_register_channel(self, kCompatHubChannelName, SC_NET_CH_RELIABLE, &ch) == SC_OK) {
            rt.channel = ch;
            if (SC_SDK_HAS(api, net_set_handler))
                api->net_set_handler(self, ch, &on_net_recv, nullptr, nullptr);
        }
    }
    if (SC_SDK_HAS(api, sync_kv_subscribe)) {
        ScSubHandle sub = SC_SUB_HANDLE_INVALID;
        if (api->sync_kv_subscribe(self, "active_slugs", &on_sync_kv_slugs, nullptr, nullptr, &sub) == SC_OK)
            g_hub.sub_active_slugs = sub;
    }

    // Register lightweight lifecycle hooks at fallback priority (+500) so native SDK mods
    // at default priority 0 always execute first, and admin console hook at -100 so
    // `compathub ...` runs BEFORE shim_stages' cheat guard (+500).
    g_hub.h_session_start = rt.add_hook(SC_HOOK_SESSION_START, kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_session_end   = rt.add_hook(SC_HOOK_SESSION_END,   kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_world_enter   = rt.add_hook(SC_HOOK_WORLD_ENTER,   kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_world_change  = rt.add_hook(SC_HOOK_WORLD_CHANGE,  kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_stage_change  = rt.add_hook(SC_HOOK_STAGE_CHANGE,  kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_player_join   = rt.add_hook(SC_HOOK_PLAYER_JOIN,   kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_player_leave  = rt.add_hook(SC_HOOK_PLAYER_LEAVE,  kCompatHubFallbackPriority, &on_lifecycle_event);
    g_hub.h_cheat_cmd     = rt.add_hook(SC_HOOK_CHEAT_COMMAND, kCompatHubAdminCmdPriority, &on_cheat_command);

    if (SC_SDK_HAS(api, diag_set_context))
        api->diag_set_context(self, &on_diag_context, nullptr, nullptr);

    // Scan installed mods and activate only required limits & shims.
    scan_and_apply(rt);

    g_mod_info = ScModInfo{};
    g_mod_info.abi_version = SC_MOD_ABI_VERSION;
    g_mod_info.struct_size = static_cast<uint32_t>(sizeof(ScModInfo));
    g_mod_info.id = kCompatHubModId;
    g_mod_info.name = "SporeCoop CompatHub (100+ Mods + SporeEat)";
    g_mod_info.version = kCompatHubVersion;
    g_mod_info.author = "SporeCoop";
    g_mod_info.description = "Bundled compatibility hub detecting 103+ verified Spore mods and activating SDK v1.1 shims.";
    g_mod_info.kind = SC_MOD_KIND_SDK_DLL;
    g_mod_info.tier = SC_MOD_TIER_ASSET_COMPAT;
    g_mod_info.flags = SC_MOD_FLAG_HOT_RELOADABLE | SC_MOD_FLAG_HAS_OPTIONS | SC_MOD_FLAG_USES_NET;
    g_mod_info.on_unload = &compathub_on_unload;
    return &g_mod_info;
}

extern "C" SC_MOD_EXPORT int32_t SC_CDECL sporecoop_mod_can_unload(void)
{
    return 1;
}
