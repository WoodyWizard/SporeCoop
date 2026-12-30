// SporeCoopSetup.exe: install, update and uninstall SporeCoop with one button.
// Finds the game (GOG and EA registry keys, the folder the setup runs from, common folders, or
// Browse), tells whether the game build is the tested one, installs the newest release from the
// project's GitHub releases (or the update pack next to the setup, offline) and removes it again.
//
// Silent mode for scripts and tests:
//   SporeCoopSetup.exe /S [/dir:<game folder>] [/pack:<file.pack>] [/api:<releases/latest url>]
//                      [/version:<ver>] [/uninstall] [/downgrade] [/log:<file>]   exit code 0 = done
// (/downgrade: install the setup's pack or chosen version also when it is older than the installed SporeCoop)
#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>
#include <tlhelp32.h>

#include <algorithm>
#include <atomic>
#include <memory>
#include <string>
#include <vector>

#include "../updater/sha256.h"
#include "install.h"
#include "setup_logic.h"
#include "../updater/winupdate.h"

#ifndef SETUP_VERSION
#define SETUP_VERSION "dev"
#endif

namespace {

// builds with a symbol database (data/symbols/*_<first 8 hex>.sym)
constexpr const char* kGog2024Sha = "dc04aee5a3debc3f1ad4c1a937460e99a29b9bd3bc285008be83615dd5e59a37";
constexpr const char* kGog2024Code = "5a8267b23a1b916d7e920942d8375ea7fdb2d10a12aca0e603168a8a649f5f8f"; // code_sha256
constexpr const char* kSteamSha = "3010a413f9a4a05ee9c4de24756c1c94c7fb218f70cad29bcf5bc0b4abfa2466";
constexpr const char* kGog2024Data = "ae1f385a50edee3b3159289eb7074556756b8f6d60a76d111172aba836f1eda9"; // data_sha256
constexpr UINT WM_DONE = WM_APP + 1, WM_INFO = WM_APP + 2, WM_PROGRESS = WM_APP + 3;

struct Options {
    bool silent = false, uninstall = false;
    std::wstring dir, log;
    inst::Options inst;
} g_opt;
wchar_t g_log_path[MAX_PATH * 2] = {}; // POD copy for log() so background threads never touch g_opt on exit (BUG-1767)

HWND g_wnd, g_dir, g_game, g_inst, g_latest, g_ver, g_status, g_install, g_remove, g_close;
HFONT g_font, g_bold;
// BUG-1545 / BUG-2180: version picker state (keeps explicit /version: independent of provisional local fallback)
inst::VersionPickerState g_picker;
// BUG-0077 / BUG-1767: shared_ptr keeps ReleaseBox alive if check_thread outlives wWinMain exit
std::shared_ptr<upd::ReleaseBox> g_rel = std::make_shared<upd::ReleaseBox>();
std::shared_ptr<std::atomic<bool>> g_check_cancel = std::make_shared<std::atomic<bool>>(false);
HANDLE g_check = nullptr;
std::atomic<bool> g_busy{false};
HANDLE g_job = nullptr; // BUG-0139: the running job's thread (waited for before the setup ends)

using inst::is_game;

std::wstring trim_slash(std::wstring p)
{
    for (;;) {
        if (p.size() >= 2 && p.back() == L'.' && (p[p.size() - 2] == L'\\' || p[p.size() - 2] == L'/')) {
            p.pop_back(); // BUG-1767: normalize "D:\." -> "D:\" and "C:\Spore\." -> "C:\Spore\"
            continue;
        }
        if (p.size() > 3 && (p.back() == L'\\' || p.back() == L'/')) {
            p.pop_back();
            continue;
        }
        break;
    }
    return p;
}

std::wstring reg_str(HKEY root, const wchar_t* key, const wchar_t* value)
{
    // BUG-1766: open subkey with KEY_WOW64_* view and reset buffer size on each iteration
    for (REGSAM view : {KEY_WOW64_32KEY, KEY_WOW64_64KEY}) {
        HKEY h = nullptr;
        if (RegOpenKeyExW(root, key, 0, KEY_READ | view, &h) != ERROR_SUCCESS)
            continue;
        wchar_t b[MAX_PATH * 2] = {};
        DWORD sz = sizeof b;
        LONG r = RegGetValueW(h, nullptr, value, RRF_RT_REG_SZ, nullptr, b, &sz);
        RegCloseKey(h);
        if (r == ERROR_SUCCESS)
            return b;
    }
    return {};
}

std::wstring join_path(const std::wstring& root, const wchar_t* rel)
{
    if (!root.empty() && (root.back() == L'\\' || root.back() == L'/'))
        return root + (rel[0] == L'\\' ? rel + 1 : rel);
    return root + (rel[0] == L'\\' ? std::wstring(rel) : L"\\" + std::wstring(rel));
}

std::wstring parent(std::wstring p)
{
    p = trim_slash(p);
    if (p.size() == 3 && p[1] == L':' && (p[2] == L'\\' || p[2] == L'/'))
        return {}; // already at drive root (e.g. "D:\")
    size_t k = p.find_last_of(L"\\/");
    if (k == std::wstring::npos ||
        (k <= 1 && p.size() >= 2 && (p[0] == L'\\' || p[0] == L'/') && (p[1] == L'\\' || p[1] == L'/')))
        return {};
    std::wstring up = p.substr(0, k);
    if (up.size() == 2 && up[1] == L':')
        up += L'\\'; // "D:\Spore" -> "D:\"
    return up;
}

std::vector<uint8_t> read_file(const std::wstring& path);

// Steam's library folders: Steam's own folder (registry, else the default one) and every library in
// its libraryfolders.vdf (BUG-0391: the game is often not in Steam's own folder)
std::vector<std::wstring> steam_libraries()
{
    std::vector<std::wstring> steam = {reg_str(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"),
                                       reg_str(HKEY_LOCAL_MACHINE, L"Software\\Valve\\Steam", L"InstallPath"),
                                       L"C:\\Program Files (x86)\\Steam"};
    std::vector<std::wstring> libs;
    auto add_lib = [&](std::wstring l) {
        for (auto& ch : l)
            if (ch == L'/')
                ch = L'\\';
        l = trim_slash(l);
        for (auto& x : libs)
            if (!_wcsicmp(x.c_str(), l.c_str()))
                return;
        libs.push_back(l);
    };
    for (auto& s : steam) {
        if (s.empty())
            continue;
        add_lib(s);
        std::vector<uint8_t> vdf = read_file(trim_slash(s) + L"\\steamapps\\libraryfolders.vdf");
        for (auto& l : inst::steam_libraries(std::string(vdf.begin(), vdf.end())))
            add_lib(l);
    }
    return libs;
}
std::vector<std::wstring> g_libs; // steam_libraries() at the start

// Steam's game folders: Galactic Adventures (app 24720, "Spore 24720") first, then base Spore
std::vector<std::wstring> steam_spore_dirs()
{
    std::vector<std::wstring> out;
    for (auto& l : g_libs) {
        if (inst::g_ga_dir_fix)
            for (auto& g : inst::ga_folders(l))
                out.push_back(g);
        out.push_back(l + L"\\steamapps\\common\\Spore");
    }
    return out;
}

// the game folder (the one with SporebinEP1 and Data); else a Spore folder without Galactic
// Adventures (the window then says so, BUG-0391)
std::wstring find_game()
{
    std::vector<std::wstring> c;
    c.push_back(reg_str(HKEY_LOCAL_MACHINE, L"Software\\GOG.com\\Games\\1948823323", L"PATH"));
    c.push_back(parent(parent(reg_str(HKEY_LOCAL_MACHINE, L"Software\\GOG.com\\Games\\1948823323", L"EXE"))));
    c.push_back(reg_str(HKEY_LOCAL_MACHINE, L"Software\\electronic arts\\spore", L"installloc"));
    c.push_back(reg_str(HKEY_LOCAL_MACHINE, L"Software\\electronic arts\\SPORE(TM)", L"InstallLoc"));
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring here = parent(self);
    c.push_back(here);          // SPORE\SporeCoopSetup.exe
    c.push_back(parent(here));  // SPORE\SporebinEP1\SporeCoopSetup.exe
    for (const wchar_t* d : {L"C:\\GOG Games\\SPORE", L"C:\\Program Files (x86)\\GOG Galaxy\\Games\\SPORE",
                             L"C:\\Program Files (x86)\\GOG.com\\SPORE", L"C:\\Program Files (x86)\\Electronic Arts\\SPORE",
                             L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\Spore"})
        c.push_back(d);
    if (inst::g_ga_fix)
        for (auto& d : steam_spore_dirs())
            c.push_back(d);
    if (inst::g_ga_fix)
        for (auto& d : c)
            d = inst::game_root_of(d);
    return inst::resolve_root(inst::pick_game(c), g_libs); // base Spore found: its GA folder (Steam)
}

std::vector<uint8_t> read_file(const std::wstring& path)
{
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (256ll << 20)) {
        CloseHandle(f);
        return {};
    }
    std::vector<uint8_t> b((size_t)sz.QuadPart);
    DWORD got = 0;
    ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr);
    CloseHandle(f);
    b.resize(got);
    return b;
}

std::string code_sha(const std::vector<uint8_t>& d, bool data = false) { return upd::pe_code_sha(d, data); }

bool game_running()
{
    HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (s == INVALID_HANDLE_VALUE)
        return false;
    PROCESSENTRY32W e{sizeof e};
    bool found = false;
    for (BOOL ok = Process32FirstW(s, &e); ok; ok = Process32NextW(s, &e))
        if (!lstrcmpiW(e.szExeFile, L"SporeApp.exe"))
            found = true;
    CloseHandle(s);
    return found;
}

void log(const std::string& s)
{
    if (!g_log_path[0])
        return;
    HANDLE f = CreateFileW(g_log_path, FILE_APPEND_DATA, FILE_SHARE_READ, nullptr, OPEN_ALWAYS, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    std::string l = s + "\r\n";
    DWORD w;
    WriteFile(f, l.data(), (DWORD)l.size(), &w, nullptr);
    CloseHandle(f);
}

std::string explicit_pack_version(const inst::Options& opt)
{
    if (opt.pack.empty())
        return {};
    std::string v = upd::pack_version_of(upd::narrow(opt.pack));
    if (v.empty()) // BUG-1766: read pack header version for custom /pack: filenames
        v = upd::read_pack_version(opt.pack);
    return v;
}

std::string newest_local_pack_version(const inst::Options& opt)
{
    std::string pv = explicit_pack_version(opt);
    if (!pv.empty())
        return pv;
    auto all = inst::local_pack_versions(opt.pack_dir);
    return all.empty() ? std::string() : all[0];
}

std::wstring self_dir()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    return parent(self);
}

// ---------------- window ----------------
std::wstring dir_text()
{
    wchar_t b[MAX_PATH * 2];
    GetWindowTextW(g_dir, b, MAX_PATH * 2);
    return trim_slash(b);
}

// the game folder the setup works on: the typed folder, or its parent when that is SporeBin or
// SporebinEP1 (BUG-0391)
std::wstring chosen_root(std::string* note = nullptr) { return inst::resolve_root(dir_text(), g_libs, note); }

void rebuild_versions()
{
    if (!g_ver)
        return;
    SendMessageW(g_ver, CB_RESETCONTENT, 0, 0);
    upd::ReleaseInfo ri = g_rel->get();
    std::string ep_ver = explicit_pack_version(g_opt.inst);
    std::vector<std::string> local_vers =
        g_opt.inst.pack.empty() ? inst::local_pack_versions(g_opt.inst.pack_dir) : std::vector<std::string>{};
    inst::rebuild_version_picker(g_picker, ri, local_vers, ep_ver, inst::g_version_pick_fix);
    if (!inst::g_version_pick_fix) {
        EnableWindow(g_ver, FALSE);
        return;
    }
    for (const auto& item : g_picker.items)
        SendMessageW(g_ver, CB_ADDSTRING, 0, (LPARAM)upd::widen(item.label).c_str());
    if (!g_picker.items.empty())
        SendMessageW(g_ver, CB_SETCURSEL, g_picker.selected_index, 0);
}

// BUG-1792 (CORE-17): cache SporeApp.exe SHA-256 and build classification by (path, size, mtime)
// so refresh() on the UI thread hashes at most once instead of 3-5x per keystroke.
struct ExeBuildCache {
    bool valid = false;
    std::wstring path;
    uint64_t size = 0;
    uint64_t mtime = 0;
    std::wstring label;
    bool unsupported = false;
} g_exe_cache;

void classify_spore_exe(const std::wstring& exe_path, std::wstring& game, bool& unsupported)
{
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    bool have_stat = GetFileAttributesExW(exe_path.c_str(), GetFileExInfoStandard, &fa) != FALSE &&
                     !(fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
    uint64_t sz = have_stat ? (((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow) : 0;
    uint64_t mt = have_stat ? (((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime) : 0;
    if (have_stat && g_exe_cache.valid && g_exe_cache.path == exe_path &&
        g_exe_cache.size == sz && g_exe_cache.mtime == mt) {
        game = g_exe_cache.label;
        unsupported = g_exe_cache.unsupported;
        return;
    }
    std::vector<uint8_t> exe = read_file(exe_path);
    std::string sha = upd::sha256_hex(exe);
    unsupported = false;
    if (sha == inst::kGog2016Sha) {
        game = L"Game: Spore Galactic Adventures, GOG 2016 build: this game version is not supported. Please update "
               L"to the current GOG or Steam version of Spore.";
        unsupported = true;
    } else if (sha == kGog2024Sha) {
        game = L"Game: Spore Galactic Adventures, GOG 2024 build (supported)";
    } else if (code_sha(exe) == kGog2024Code) {
        game = L"Game: Spore Galactic Adventures, same code as the GOG 2024 build (should work, not tested)";
    } else if (sha == kSteamSha) {
        game = L"Game: Spore Galactic Adventures, Steam build (supported)";
    } else if (code_sha(exe, true) == kGog2024Data) {
        game = L"Game: Spore Galactic Adventures, the GOG 2024 build under Steam's DRM (should work)";
    } else {
        game = L"Game: Spore Galactic Adventures, a build SporeCoop has not been tested with yet";
    }
    if (have_stat && !exe.empty()) {
        g_exe_cache.valid = true;
        g_exe_cache.path = exe_path;
        g_exe_cache.size = sz;
        g_exe_cache.mtime = mt;
        g_exe_cache.label = game;
        g_exe_cache.unsupported = unsupported;
    } else {
        g_exe_cache.valid = false;
    }
}

void refresh()
{
    std::string note; // BUG-0391: "Galactic Adventures is installed in ...\Spore 24720: using that folder."
    std::wstring root = chosen_root(&note);
    std::wstring game;
    bool unsupported = false;
    if (!is_game(root))
        game = upd::widen("Game: " + inst::folder_problem(root));
    else
        classify_spore_exe(join_path(root, L"\\SporebinEP1\\SporeApp.exe"), game, unsupported);
    if (!note.empty())
        game = upd::widen(note) + L"\n" + game;
    SetWindowTextW(g_game, game.c_str());
    std::string v = is_game(root) ? upd::installed_version(root) : "";
    SetWindowTextW(g_inst, upd::widen("Installed: " + (v.empty() ? std::string("not installed") : "SporeCoop " + v)).c_str());
    upd::ReleaseInfo ri = g_rel->get();
    std::string latest = ri.ok ? "Newest release: SporeCoop " + ri.rel.version +
                                     (ri.rel.from_web ? " (from the release page)" : "")
                         : !ri.done ? "Newest release: checking GitHub..."
                         : !ri.releases.empty()
                               ? "Newest release: unknown (" + (ri.err.empty() ? std::string("choose a version below") : ri.err) + ")"
                               : "Newest release: GitHub not reachable (" + ri.err + ")";
    SetWindowTextW(g_latest, upd::widen(latest).c_str());
    // BUG-0094 / BUG-1545 / BUG-2180: the version the button installs: the chosen version from the picker,
    // or the pack next to the setup / GitHub's newest release when no explicit choice is blocking
    std::string lp_ver = newest_local_pack_version(g_opt.inst);
    std::string next;
    if (inst::g_version_pick_fix) {
        if (!g_picker.needs_explicit_choice) {
            next = !g_picker.effective_version.empty() ? g_picker.effective_version : lp_ver;
            if (g_picker.effective_version.empty() && ri.ok &&
                (next.empty() || upd::compare_versions(ri.rel.version, next) > 0))
                next = ri.rel.version;
        }
    } else {
        next = lp_ver;
        if (ri.ok && (next.empty() || upd::compare_versions(ri.rel.version, next) > 0))
            next = ri.rel.version;
    }
    if (!inst::g_fix) // the old label: GitHub's release only
        next = ri.ok ? ri.rel.version : "";
    int cmp = next.empty() || v.empty() ? 0 : upd::compare_versions(next, v);
    std::string btn = v.empty() ? (next.empty() ? "Install" : "Install " + next)
                      : cmp > 0 ? "Update to " + next
                      : cmp < 0 && inst::g_fix ? "Install older " + next
                                               : (next.empty() ? "Reinstall" : "Reinstall " + next);
    SetWindowTextW(g_install, upd::widen(btn).c_str());
    bool any_ver = inst::picker_has_selectable_items(g_picker);
    bool need_choice = inst::g_version_pick_fix && g_picker.needs_explicit_choice;
    if (g_ver)
        EnableWindow(g_ver, inst::g_version_pick_fix && !g_busy && any_ver);
    EnableWindow(g_install, is_game(root) && !unsupported && !g_busy && !need_choice);
    EnableWindow(g_remove, is_game(root) && inst::has_sporecoop(root) && !g_busy); // BUG-0851: also half removed
    if (g_close && inst::g_fix) // BUG-0139: no closing while files are swapped
        EnableWindow(g_close, !g_busy);
}

// BUG-1767: owns all state needed by check_thread so early window close never races CRT global destructors
struct CheckCtx {
    std::shared_ptr<upd::ReleaseBox> rel;
    std::string api;
    bool version_pick = true;
    HWND wnd = nullptr;
    std::shared_ptr<std::atomic<bool>> cancel;
};

DWORD WINAPI check_thread(void* p)
{
    std::unique_ptr<CheckCtx> ctx((CheckCtx*)p);
    upd::ReleaseInfo ri;
    if (ctx->version_pick) {
        bool listed = upd::list_releases(ctx->api, ri.releases, ri.err, ctx->cancel.get());
        if (listed) {
            if (const upd::Release* def = inst::default_release(ri.releases)) {
                ri.rel = *def;
                ri.ok = true;
                ri.err.clear();
            } else {
                ri.ok = false;
                if (ri.err.empty())
                    ri.err = "no stable release found";
            }
        }
    } else {
        ri.ok = upd::latest_release(ctx->api, ri.rel, ri.err, ctx->cancel.get());
    }
    ri.done = true;
    if (ri.ok)
        ri.err.clear();
    ctx->rel->merge(ri); // an install job may have fetched it already (one lock: BUG-0244)
    if (!ctx->cancel->load() && ctx->wnd)
        PostMessageW(ctx->wnd, WM_INFO, 0, 0);
    return 0;
}

struct Job {
    bool uninstall;
    std::wstring root;
    inst::Options opt;
    std::shared_ptr<upd::ReleaseBox> rel;
    HWND wnd = nullptr;
    std::string msg;
    bool ok = false;
    inst::Result res = inst::Result::Failed;
    std::string older, installed; // res == Older
    inst::ResolvedTarget target;  // BUG-2183: immutable target resolved during first attempt
};

int g_done_delay_ms; // SPORECOOP_SETUP_TEST_DONE_DELAY (tests, BUG-0853)

DWORD WINAPI job_thread(void* p)
{
    auto* j = (Job*)p;
    if (j->uninstall)
        j->ok = inst::do_uninstall(j->root, j->msg);
    else {
        j->res = inst::do_install(
            j->root, j->opt, *j->rel, j->msg,
            [wnd = j->wnd](uint64_t got, uint64_t total) {
                // BUG-1767: post progress to UI thread instead of synchronous cross-thread SetWindowTextW
                if (wnd && total) {
                    unsigned pct = (unsigned)std::min<uint64_t>(100, got * 100 / total);
                    PostMessageW(wnd, WM_PROGRESS, (WPARAM)pct, 0);
                }
            },
            &j->older, &j->installed, &j->target);
        j->ok = j->res == inst::Result::Ok;
    }
    if (g_done_delay_ms > 0) // tests (BUG-0853): the files are in place, the window hears of it later
        Sleep((DWORD)g_done_delay_ms);
    PostMessageW(j->wnd, WM_DONE, 0, (LPARAM)j);
    return 0;
}

bool g_test_mode; // SPORECOOP_SETUP_TEST_DELAY set: no "Spore is running" question (tests)

void launch_job(bool uninstall, std::wstring root, inst::Options job_opt)
{
    if (g_busy)
        return;
    g_busy = true;
    SetWindowTextW(g_status, uninstall ? L"Removing SporeCoop..." : L"Installing SporeCoop...");
    refresh();
    auto* j = new Job{uninstall, std::move(root), std::move(job_opt), g_rel, g_wnd, {}, false};
    if (g_job) {
        CloseHandle(g_job);
        g_job = nullptr;
    }
    g_job = CreateThread(nullptr, 0, job_thread, j, 0, nullptr);
    if (!g_job) {
        // BUG-1767: recover cleanly if CreateThread fails instead of freezing the window and leaking j
        delete j;
        g_busy = false;
        SetWindowTextW(g_status, L"Cannot start the installer thread.");
        refresh();
    }
}

void start_job(bool uninstall, bool downgrade = false, bool skip_running_check = false)
{
    if (g_busy)
        return;
    inst::Options job_opt = g_opt.inst;
    job_opt.downgrade = job_opt.downgrade || downgrade;
    if (!uninstall) {
        std::string block_reason;
        if (!inst::build_gui_install_options(explicit_pack_version(g_opt.inst), g_picker, inst::g_version_pick_fix,
                                             job_opt.pack, job_opt.version, block_reason)) {
            SetWindowTextW(g_status, upd::widen(block_reason).c_str());
            return;
        }
    }
    if (!skip_running_check && !g_test_mode && game_running() &&
        MessageBoxW(g_wnd, L"Spore is running. Close it first for a clean install.\n\nContinue anyway?",
                    L"SporeCoop Setup", MB_YESNO | MB_ICONWARNING) != IDYES)
        return;
    launch_job(uninstall, chosen_root(), std::move(job_opt));
}

// Win32 CommandLineToArgvW-compatible argument quoting (BUG-1767: doubles trailing backslashes before ")
std::wstring quote_arg(const std::wstring& s)
{
    std::wstring out = L"\"";
    size_t bs = 0;
    for (wchar_t c : s) {
        if (c == L'\\') {
            bs++;
        } else if (c == L'"') {
            out.append(bs * 2 + 1, L'\\');
            out += L'"';
            bs = 0;
        } else {
            if (bs) {
                out.append(bs, L'\\');
                bs = 0;
            }
            out += c;
        }
    }
    if (bs)
        out.append(bs * 2, L'\\');
    out += L'"';
    return out;
}

void elevate()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring args = quote_arg(L"/dir:" + chosen_root());
    if (!g_opt.inst.pack.empty())
        args += L" " + quote_arg(L"/pack:" + g_opt.inst.pack);
    std::string fwd_ver = inst::picker_forward_version(g_picker);
    if (inst::g_version_pick_fix && !fwd_ver.empty())
        args += L" " + quote_arg(L"/version:" + upd::widen(fwd_ver));
    if (!g_opt.inst.api.empty() && g_opt.inst.api != upd::kLatestUrl)
        args += L" " + quote_arg(L"/api:" + upd::widen(g_opt.inst.api));
    if (g_opt.inst.downgrade)
        args += L" /downgrade";
    if (!g_opt.log.empty())
        args += L" " + quote_arg(L"/log:" + g_opt.log);
    if ((INT_PTR)ShellExecuteW(g_wnd, L"runas", self, args.c_str(), nullptr, SW_SHOWNORMAL) > 32)
        PostQuitMessage(0);
}

HWND add(const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w, int h, int id = 0, bool bold = false)
{
    HWND c = CreateWindowExW(cls == std::wstring(L"EDIT") ? WS_EX_CLIENTEDGE : 0, cls, text, WS_CHILD | WS_VISIBLE | style,
                             x, y, w, h, g_wnd, (HMENU)(INT_PTR)id, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)(bold ? g_bold : g_font), TRUE);
    return c;
}

enum { ID_BROWSE = 10, ID_INSTALL, ID_REMOVE, ID_CLOSE, ID_DIR, ID_VERSION };

LRESULT CALLBACK wndproc(HWND w, UINT m, WPARAM wp, LPARAM lp)
{
    switch (m) {
    case WM_CREATE: {
        g_wnd = w;
        inst::seed_picker_version(g_picker, g_opt.inst.version, !g_opt.inst.pack.empty());
        NONCLIENTMETRICSW nm{sizeof nm};
        SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof nm, &nm, 0);
        g_font = CreateFontIndirectW(&nm.lfMessageFont);
        LOGFONTW lf = nm.lfMessageFont;
        lf.lfWeight = FW_BOLD;
        lf.lfHeight = lf.lfHeight * 3 / 2;
        g_bold = CreateFontIndirectW(&lf);
        add(L"STATIC", L"SporeCoop " SETUP_VERSION, 0, 20, 14, 520, 28, 0, true);
        add(L"STATIC", L"Play every stage of Spore together. This installs the mod into your game folder.", 0, 20,
            44, 520, 20);
        add(L"STATIC", L"Game folder (the one with SporebinEP1):", 0, 20, 78, 520, 18);
        g_dir = add(L"EDIT", upd::widen(upd::narrow(find_game())).c_str(), ES_AUTOHSCROLL, 20, 98, 420, 24, ID_DIR);
        add(L"BUTTON", L"Browse...", BS_PUSHBUTTON, 448, 97, 92, 26, ID_BROWSE);
        // two lines each: "Galactic Adventures is not installed: ..." (BUG-0391), a GitHub error (BUG-0392)
        // the folder note + the build: three lines (the Steam GA folder, BUG-0391)
        g_game = add(L"STATIC", L"", 0, 20, 134, 520, 50);
        g_inst = add(L"STATIC", L"", 0, 20, 186, 520, 18);
        g_latest = add(L"STATIC", L"", 0, 20, 208, 520, 34);
        add(L"STATIC", L"Version to install:", 0, 20, 249, 125, 20);
        g_ver = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_VSCROLL | WS_TABSTOP, 150, 245, 390, 220, ID_VERSION);
        g_install = add(L"BUTTON", L"Install", BS_DEFPUSHBUTTON, 20, 286, 190, 32, ID_INSTALL);
        g_remove = add(L"BUTTON", L"Uninstall", BS_PUSHBUTTON, 220, 286, 120, 32, ID_REMOVE);
        g_close = add(L"BUTTON", L"Close", BS_PUSHBUTTON, 440, 286, 100, 32, ID_CLOSE);
        g_status = add(L"STATIC", L"", 0, 20, 330, 520, 54);
        add(L"STATIC", L"github.com/WoodyWizard/SporeCoop  -  every player needs the same SporeCoop version", 0, 20,
            394, 520, 18);
        rebuild_versions();
        refresh();
        auto* ctx = new CheckCtx{g_rel, g_opt.inst.api, inst::g_version_pick_fix, w, g_check_cancel};
        g_check = CreateThread(nullptr, 0, check_thread, ctx, 0, nullptr);
        if (!g_check)
            delete ctx;
        return 0;
    }
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_BROWSE: {
            BROWSEINFOW bi{};
            bi.hwndOwner = w;
            bi.lpszTitle = L"Choose the SPORE folder (the one with SporebinEP1)";
            bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
            if (LPITEMIDLIST id = SHBrowseForFolderW(&bi)) {
                wchar_t p[MAX_PATH];
                if (SHGetPathFromIDListW(id, p)) {
                    std::wstring r = trim_slash(p);
                    if (inst::g_ga_fix)
                        r = inst::game_root_of(r); // picked SporeBin or SporebinEP1 itself (BUG-0391)
                    else if (!is_game(r) && is_game(parent(r)))
                        r = parent(r); // picked SporebinEP1 itself
                    SetWindowTextW(g_dir, r.c_str());
                }
                CoTaskMemFree(id);
            }
            refresh();
            return 0;
        }
        case ID_DIR:
            if (HIWORD(wp) == EN_CHANGE)
                refresh();
            return 0;
        case ID_VERSION:
            if (HIWORD(wp) == CBN_SELCHANGE) {
                LRESULT sel = SendMessageW(g_ver, CB_GETCURSEL, 0, 0);
                bool had_banner = !g_picker.items.empty() && !g_picker.items[0].selectable;
                if (inst::select_picker_index(g_picker, (int)sel) && had_banner)
                    rebuild_versions();
                refresh();
            }
            return 0;
        case ID_INSTALL:
            start_job(false);
            return 0;
        case ID_REMOVE:
            start_job(true);
            return 0;
        case ID_CLOSE:
            if (inst::g_fix) {
                SendMessageW(w, WM_CLOSE, 0, 0);
                return 0;
            }
            DestroyWindow(w);
            return 0;
        }
        break;
    case WM_INFO: {
        rebuild_versions();
        refresh();
        // BUG-0392 / BUG-2180: inform the user when an explicit /version: is unavailable, or when
        // GitHub did not answer and no local pack is present
        upd::ReleaseInfo ri = g_rel->get();
        wchar_t st[8] = {};
        GetWindowTextW(g_status, st, 8);
        if (inst::g_version_pick_fix && g_picker.explicit_unavailable && !g_busy && !st[0]) {
            SetWindowTextW(g_status,
                           upd::widen("SporeCoop " + g_picker.explicit_version +
                                      " was not found. Choose an available version from the list.")
                               .c_str());
        } else if (inst::g_ga_fix && ri.done && !ri.ok && ri.releases.empty() && !g_busy && !st[0] &&
                   newest_local_pack_version(g_opt.inst).empty()) {
            SetWindowTextW(g_status, upd::widen(std::string("GitHub does not answer. ") + inst::kManualInstall).c_str());
        }
        return 0;
    }
    case WM_PROGRESS: {
        if (g_busy && g_status) {
            wchar_t b[96];
            swprintf(b, 96, L"Downloading SporeCoop... %u %%", (unsigned)wp);
            SetWindowTextW(g_status, b);
        }
        return 0;
    }
    case WM_DONE: {
        auto* j = (Job*)lp;
        g_busy = false;
        SetWindowTextW(g_status, upd::widen(j->msg).c_str());
        bool denied = !j->ok && j->msg.find("administrator") != std::string::npos;
        refresh();
        if (j->res == inst::Result::Older && !g_opt.silent) {
            // BUG-0094 / BUG-2183: bind downgrade confirmation to the original job's immutable root,
            // exact resolved target (pack or release), and installed version; revalidate before retry.
            inst::DowngradeConfirmation conf;
            conf.root = j->root;
            conf.orig_opt = {j->opt.pack, j->opt.version, j->opt.downgrade, j->opt.expected_version,
                             j->opt.expected_installed, j->opt.has_pinned_release, j->opt.pinned_release};
            conf.target = j->target;
            if (conf.target.version.empty())
                conf.target.version = j->older;
            if (conf.target.installed.empty())
                conf.target.installed = j->installed;
            inst::Options base_opt = j->opt;
            delete j;

            for (int tries = 0; tries < 3; tries++) {
                std::wstring q = upd::widen("SporeCoop " + conf.target.installed +
                                            " is installed. This setup has the older version " + conf.target.version +
                                            ".\n\nEvery player needs the same version. Install " + conf.target.version +
                                            " anyway?");
                bool yes =
                    MessageBoxW(w, q.c_str(), L"SporeCoop Setup", MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES;
                if (!yes)
                    return 0;
                std::wstring cur_root = chosen_root();
                std::string cur_installed = is_game(conf.root) ? upd::installed_version(conf.root) : "";
                inst::DowngradeOptions retry_dopt;
                std::string reason;
                inst::DowngradeRetryAction act =
                    inst::prepare_downgrade_retry(conf, cur_root, cur_installed, retry_dopt, reason);
                if (act == inst::DowngradeRetryAction::Proceed) {
                    inst::Options retry_opt = base_opt;
                    retry_opt.pack = retry_dopt.pack;
                    retry_opt.version = retry_dopt.version;
                    retry_opt.downgrade = retry_dopt.downgrade;
                    retry_opt.expected_version = retry_dopt.expected_version;
                    retry_opt.expected_installed = retry_dopt.expected_installed;
                    retry_opt.has_pinned_release = retry_dopt.has_pinned_release;
                    retry_opt.pinned_release = retry_dopt.pinned_release;
                    launch_job(false, conf.root, std::move(retry_opt));
                    return 0;
                }
                if (act == inst::DowngradeRetryAction::Reconfirm && tries + 1 < 3) {
                    conf.target.installed = cur_installed;
                    continue;
                }
                SetWindowTextW(g_status,
                               upd::widen(reason.empty() ? std::string("Downgrade cancelled: target state changed.")
                                                         : reason)
                                   .c_str());
                refresh();
                return 0;
            }
            return 0;
        }
        if (!j->ok && !g_test_mode && !g_opt.silent && j->msg.find(inst::kManualInstall) != std::string::npos)
            MessageBoxW(w, upd::widen(j->msg).c_str(), L"SporeCoop Setup", MB_OK | MB_ICONWARNING); // BUG-0392
        if (denied && MessageBoxW(w, L"Windows does not let normal programs change this folder.\n\nRestart the setup as "
                                     L"administrator?", L"SporeCoop Setup", MB_YESNO | MB_ICONQUESTION) == IDYES)
            elevate();
        delete j;
        return 0;
    }
    case WM_CLOSE:
        if (g_busy && inst::g_fix) {
            // BUG-0139: closing now killed the job between two file moves (a missing steam_api.dll)
            SetWindowTextW(g_status, L"Please wait: SporeCoop's files are being changed. The window closes after that.");
            MessageBeep(MB_ICONWARNING);
            return 0;
        }
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        g_check_cancel->store(true);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(w, m, wp, lp);
}

void parse_args()
{
    int n = 0;
    LPWSTR* a = CommandLineToArgvW(GetCommandLineW(), &n);
    for (int i = 1; i < n; i++) {
        std::wstring s = a[i];
        auto val = [&](const wchar_t* k) {
            size_t l = wcslen(k);
            return s.compare(0, l, k) == 0 ? s.substr(l) : std::wstring();
        };
        if (s == L"/S" || s == L"/s")
            g_opt.silent = true;
        else if (s == L"/uninstall")
            g_opt.uninstall = true;
        else if (!val(L"/dir:").empty())
            g_opt.dir = trim_slash(val(L"/dir:"));
        else if (s == L"/downgrade")
            g_opt.inst.downgrade = true;
        else if (s == L"/oldfix") // tests: the behaviour before BUG-0094 and BUG-0139
            inst::g_fix = false;
        else if (s == L"/oldga") // tests: the folder handling before BUG-0391
            inst::g_ga_fix = false;
        else if (s == L"/oldgadir") // tests: before the Steam GA folder "Spore 24720" (BUG-0391)
            inst::g_ga_dir_fix = false;
        else if (s == L"/olduninstall") // tests: the uninstall before BUG-0851
            inst::g_uninstall_fix = false;
        else if (s == L"/oldweb") // tests: the API only, before BUG-0392
            upd::g_web_fallback_fix = false;
        else if (s == L"/oldretry") // tests: one download attempt, before BUG-0755
            upd::g_retry_fix = false;
        else if (s == L"/oldmerge") // tests: the check thread's get-then-set before BUG-0244
            upd::g_release_merge_fix = false;
        else if (s == L"/oldverpick") // tests: no version selector before BUG-1545
            inst::g_version_pick_fix = false;
        else if (!val(L"/version:").empty())
            g_opt.inst.version = upd::narrow(val(L"/version:"));
        else if (!val(L"/pack:").empty())
            g_opt.inst.pack = val(L"/pack:");
        else if (!val(L"/api:").empty())
            g_opt.inst.api = upd::narrow(val(L"/api:"));
        else if (!val(L"/log:").empty()) {
            g_opt.log = val(L"/log:");
            wcsncpy(g_log_path, g_opt.log.c_str(), MAX_PATH * 2 - 1);
            g_log_path[MAX_PATH * 2 - 1] = L'\0';
        }
    }
    LocalFree(a);
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, LPWSTR, int show)
{
    parse_args();
    upd::g_log = log; // the download retries (BUG-0755) go to the /log: file
    g_libs = steam_libraries();
    g_opt.inst.pack_dir = self_dir();
    wchar_t delay[16] = {};
    if (GetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", delay, 16)) { // tests (BUG-0139)
        upd::g_swap_delay_ms = _wtoi(delay);
        g_test_mode = true;
    }
    if (GetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DONE_DELAY", delay, 16)) // tests (BUG-0853)
        g_done_delay_ms = _wtoi(delay);
    if (g_opt.silent) {
        std::wstring root = g_opt.dir.empty() ? find_game() : g_opt.dir;
        std::string note;
        if (inst::g_ga_fix)
            root = inst::resolve_root(root, g_libs, &note); // /dir: of SporeBin, SporebinEP1, Steam's base Spore (BUG-0391)
        if (!note.empty())
            log(note);
        std::string msg;
        bool ok = g_opt.uninstall ? inst::do_uninstall(root, msg)
                                  : inst::do_install(root, g_opt.inst, *g_rel, msg) == inst::Result::Ok;
        log(std::string(ok ? "OK: " : "FAILED: ") + msg);
        return ok ? 0 : 1;
    }
    INITCOMMONCONTROLSEX ic{sizeof ic, ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&ic);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    WNDCLASSW wc{};
    wc.lpfnWndProc = wndproc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"SporeCoopSetup";
    RegisterClassW(&wc);
    RECT r{0, 0, 560, 424};
    AdjustWindowRect(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX, FALSE);
    HWND w = CreateWindowW(L"SporeCoopSetup", L"SporeCoop Setup", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                           CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    if (!g_opt.dir.empty())
        SetWindowTextW(g_dir, (inst::g_ga_fix ? inst::game_root_of(g_opt.dir) : g_opt.dir).c_str());
    ShowWindow(w, show);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageW(w, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    g_check_cancel->store(true);
    if (g_job && inst::g_fix) // BUG-0139: never end the process under a running job
        WaitForSingleObject(g_job, INFINITE);
    if (g_job) {
        CloseHandle(g_job);
        g_job = nullptr;
    }
    if (g_check) {
        WaitForSingleObject(g_check, 500);
        CloseHandle(g_check);
        g_check = nullptr;
    }
    return 0;
}
