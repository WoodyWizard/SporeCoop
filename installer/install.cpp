#include "install.h"

#include <windows.h>

#include <vector>

#include "../updater/pending.h"
#include "../updater/sha256.h"

namespace inst {

bool g_fix = true;
bool g_uninstall_fix = true; // not a lab switch: setup only (BUG-0851; setup /olduninstall, win_tests --old-uninstall)
bool g_version_pick_fix = true; // not a lab switch: setup only (BUG-1545; setup /oldverpick, win_tests --old-verpick)

const upd::Release* default_release(const std::vector<upd::Release>& list)
{
    return upd::default_stable_release(list);
}

static bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static std::wstring join_root(const std::wstring& root, const wchar_t* rel)
{
    if (!root.empty() && (root.back() == L'\\' || root.back() == L'/'))
        return root + (rel[0] == L'\\' ? rel + 1 : rel);
    return root + (rel[0] == L'\\' ? std::wstring(rel) : L"\\" + std::wstring(rel));
}

bool is_game(const std::wstring& root) { return !root.empty() && exists(join_root(root, L"\\SporebinEP1\\SporeApp.exe")); }

bool is_gog2016(const std::wstring& root)
{
    if (root.empty())
        return false;
    std::wstring exe = join_root(root, L"\\SporebinEP1\\SporeApp.exe");
    HANDLE f = CreateFileW(exe.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0,
                           nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > (256ll << 20)) {
        CloseHandle(f);
        return false;
    }
    std::vector<uint8_t> b((size_t)sz.QuadPart);
    DWORD got = 0;
    bool ok = ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr) && got == b.size();
    CloseHandle(f);
    return ok && upd::sha256_hex(b) == kGog2016Sha;
}

bool g_ga_fix = true; // not a lab switch: setup only
bool g_ga_dir_fix = true; // not a lab switch: setup only

const char* const kManualInstall =
    "Install it by hand: download SporeCoop-<version>.zip from github.com/WoodyWizard/SporeCoop/releases, "
    "extract it into the game's SporebinEP1 folder and run install.bat (docs/INSTALL.md).";

static std::wstring trim_slash(std::wstring p)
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

bool spore_without_ga(const std::wstring& root)
{
    return !root.empty() && !is_game(root) && exists(join_root(root, L"\\SporeBin")) &&
           !exists(join_root(root, L"\\SporebinEP1\\SporeApp.exe"));
}

std::wstring game_root_of(const std::wstring& picked)
{
    std::wstring r = trim_slash(picked);
    if (r.empty() || is_game(r))
        return r;
    size_t k = r.find_last_of(L"\\/");
    if (k == std::wstring::npos)
        return r;
    std::wstring up = r.substr(0, k), leaf = r.substr(k + 1);
    if (up.size() == 2 && up[1] == L':')
        up += L'\\'; // "D:\SporeBin" -> "D:\"
    if (is_game(up))
        return up; // picked SporebinEP1 itself (the old rule)
    if (g_ga_fix && (!_wcsicmp(leaf.c_str(), L"SporeBin") || !_wcsicmp(leaf.c_str(), L"SporebinEP1")))
        return up; // BUG-0391: SporeBin of a Spore without Galactic Adventures: its Spore folder
    return r;
}

std::string folder_problem(const std::wstring& root)
{
    if (is_game(root))
        return {};
    if (!g_ga_fix)
        return "SporeApp.exe is not in this folder's SporebinEP1. Choose the SPORE folder.";
    if (root.empty())
        return "Choose the SPORE folder (the one with SporebinEP1).";
    if (spore_without_ga(root))
        return g_ga_dir_fix
                   ? "Galactic Adventures is not installed: SporeCoop needs Spore + Galactic Adventures (on Steam: "
                     "the Spore Galactic Adventures DLC, which Steam installs into steamapps\\common\\Spore 24720). "
                     "This Spore folder has no SporebinEP1."
                   : "Galactic Adventures is not installed: SporeCoop needs Spore + Galactic Adventures (on Steam: "
                     "the Spore Galactic Adventures DLC). This Spore folder has no SporebinEP1.";
    return "SporeApp.exe is not in this folder's SporebinEP1. Choose the SPORE folder (the one with SporebinEP1).";
}

// the key / string value pairs of a Valve KeyValues text (libraryfolders.vdf, appmanifest_*.acf):
// quoted strings with \\ and \" escapes, braces open and close sections (not kept), // comments
static std::vector<std::pair<std::string, std::string>> vdf_pairs(const std::string& vdf)
{
    std::vector<std::string> tok;
    std::vector<bool> is_str;
    for (size_t i = 0; i < vdf.size();) {
        char c = vdf[i];
        if (c == '"') {
            std::string t;
            for (i++; i < vdf.size() && vdf[i] != '"'; i++) {
                if (vdf[i] == '\\' && i + 1 < vdf.size())
                    i++;
                t += vdf[i];
            }
            i++;
            tok.push_back(t);
            is_str.push_back(true);
        } else if (c == '{' || c == '}') {
            tok.push_back(std::string(1, c));
            is_str.push_back(false);
            i++;
        } else if (c == '/' && i + 1 < vdf.size() && vdf[i + 1] == '/') {
            while (i < vdf.size() && vdf[i] != '\n')
                i++;
        } else
            i++;
    }
    std::vector<std::pair<std::string, std::string>> out;
    for (size_t i = 0; i + 1 < tok.size(); i++)
        if (is_str[i] && is_str[i + 1]) {
            out.emplace_back(tok[i], tok[i + 1]);
            i++; // the value is not a key
        }
    return out;
}

std::vector<std::wstring> steam_libraries(const std::string& vdf)
{
    std::vector<std::wstring> out;
    for (auto& [k, v] : vdf_pairs(vdf)) {
        bool digits = !k.empty() && k.find_first_not_of("0123456789") == std::string::npos;
        if (k == "path" || (digits && v.find(':') != std::string::npos)) // new format; the old "1" "D:\..."
            out.push_back(upd::widen(v));
    }
    return out;
}

std::string acf_installdir(const std::string& acf)
{
    for (auto& [k, v] : vdf_pairs(acf))
        if (!_stricmp(k.c_str(), "installdir"))
            return v;
    return {};
}

static std::string read_text(const std::wstring& p)
{
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    std::string b(64 << 10, '\0');
    DWORD got = 0;
    ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr);
    CloseHandle(f);
    b.resize(got);
    return b;
}

static std::wstring parent_of(const std::wstring& p)
{
    size_t k = p.find_last_of(L"\\/");
    return k == std::wstring::npos ? std::wstring() : p.substr(0, k);
}

// the Galactic Adventures folders a steamapps\common folder may hold: the GA app's installdir from
// steamapps\appmanifest_24720.acf, then "Spore 24720" (Steam installs GA as its own app 24720)
static std::vector<std::wstring> ga_in_common(const std::wstring& common)
{
    std::vector<std::wstring> out;
    std::string dir = acf_installdir(read_text(parent_of(common) + L"\\appmanifest_24720.acf"));
    if (!dir.empty() && dir.find_first_of("\\/:") == std::string::npos && dir != "." && dir != "..")
        out.push_back(common + L"\\" + upd::widen(dir));
    out.push_back(common + L"\\Spore 24720"); // the file system ignores case (Steam writes "spore 24720")
    return out;
}

std::vector<std::wstring> ga_folders(const std::wstring& library)
{
    return ga_in_common(trim_slash(library) + L"\\steamapps\\common");
}

std::wstring resolve_root(const std::wstring& picked, const std::vector<std::wstring>& libraries, std::string* note)
{
    if (note)
        note->clear();
    std::wstring r = game_root_of(picked);
    if (!g_ga_fix || !g_ga_dir_fix || r.empty() || is_game(r))
        return r;
    // Steam: base Spore (app 17390) in common\Spore, Galactic Adventures (app 24720) next to it in
    // common\Spore 24720; the player chose the first (BUG-0391). Also: common itself was chosen.
    std::vector<std::wstring> c = ga_in_common(r);
    if (spore_without_ga(r)) {
        for (auto& g : ga_in_common(parent_of(r)))
            c.push_back(g);
        for (auto& l : libraries)
            for (auto& g : ga_folders(l))
                c.push_back(g);
    }
    for (auto& g : c)
        if (is_game(g)) {
            if (note)
                *note = "Galactic Adventures is installed in " + upd::narrow(g) + ": using that folder.";
            return g;
        }
    return r;
}

std::wstring pick_game(const std::vector<std::wstring>& candidates)
{
    for (auto& c : candidates)
        if (is_game(trim_slash(c)))
            return trim_slash(c);
    if (g_ga_fix)
        for (auto& c : candidates)
            if (spore_without_ga(trim_slash(c)))
                return trim_slash(c);
    return {};
}

static std::vector<std::string> list_pack_names(const std::wstring& pack_dir)
{
    std::vector<std::string> names;
    if (pack_dir.empty())
        return names;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(join_root(pack_dir, L"\\SporeCoop-*.pack").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return names;
    do
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            names.push_back(upd::narrow(fd.cFileName));
    while (FindNextFileW(h, &fd));
    FindClose(h);
    return names;
}

std::wstring local_pack(const Options& opt)
{
    if (!opt.pack.empty())
        return opt.pack;
    std::vector<std::string> names = list_pack_names(opt.pack_dir);
    if (g_version_pick_fix && !opt.version.empty()) {
        // BUG-2179: search every local candidate matching opt.version and verify its pack header
        for (const auto& n : upd::match_pack_names(names, opt.version)) {
            std::wstring full = join_root(opt.pack_dir, upd::widen(n).c_str());
            std::string hdr = upd::read_pack_version(full);
            if (!hdr.empty() && upd::version_matches(hdr, opt.version))
                return full;
        }
        return {};
    }
    std::string n = g_fix ? upd::pick_pack(names) : names.empty() ? std::string() : names[0]; // old: the first listed
    return n.empty() ? std::wstring() : join_root(opt.pack_dir, upd::widen(n).c_str());
}

std::vector<std::string> local_pack_versions(const std::wstring& pack_dir)
{
    std::vector<std::string> out;
    for (const auto& n : upd::sort_pack_names_desc(list_pack_names(pack_dir))) {
        std::string file_ver = upd::pack_version_of(n);
        std::wstring full = join_root(pack_dir, upd::widen(n).c_str());
        std::string hdr = upd::read_pack_version(full);
        if (hdr.empty() || !upd::version_matches(hdr, file_ver))
            continue;
        bool dup = false;
        for (const auto& x : out)
            if (upd::version_matches(x, hdr)) {
                dup = true;
                break;
            }
        if (!dup)
            out.push_back(hdr);
    }
    return out;
}

Result do_install(const std::wstring& root, const Options& opt, upd::ReleaseBox& box, std::string& msg,
                  const upd::Progress& progress, std::string* older_version, std::string* installed,
                  ResolvedTarget* resolved)
{
    if (resolved)
        *resolved = ResolvedTarget{};
    if (!is_game(root)) {
        msg = g_ga_fix ? folder_problem(root) : "SporeApp.exe is not in " + upd::narrow(root) + "\\SporebinEP1";
        return Result::Failed;
    }
    // BUG-1125 / BUG-1766: enforce GOG 2016 unsupported-build block in both GUI and /S silent mode
    if (is_gog2016(root)) {
        msg = "Spore Galactic Adventures, GOG 2016 build: this game version is not supported. "
              "Please update to the current GOG or Steam version of Spore.";
        return Result::Failed;
    }
    upd::apply_pending(root); // an in-game update left files for the next start
    // BUG-0094: check installed version before downloading a remote pack so silent /S without /downgrade
    // and the GUI downgrade confirmation prompt never download the .pack twice.
    std::string have = upd::installed_version(root);
    // BUG-2183: if a confirmed downgrade retry was bound to an installed version that changed on disk,
    // ask again (when target is still older) or cancel safely before applying anything.
    if (!opt.expected_installed.empty() && !upd::version_matches(have, opt.expected_installed)) {
        if (!have.empty() && !opt.expected_version.empty() &&
            upd::compare_versions(opt.expected_version, have) < 0) {
            if (older_version)
                *older_version = opt.expected_version;
            if (installed)
                *installed = have;
            if (resolved) {
                resolved->version = opt.expected_version;
                resolved->installed = have;
                resolved->pack_path = opt.pack;
                resolved->has_release = opt.has_pinned_release;
                resolved->release = opt.pinned_release;
            }
            msg = "SporeCoop " + have + " is now installed instead of " + opt.expected_installed +
                  ": confirm downgrading to " + opt.expected_version + " again.";
            return Result::Older;
        }
        msg = "The installed SporeCoop version changed from " + opt.expected_installed + " to " +
              (have.empty() ? std::string("not installed") : have) + ": nothing changed.";
        return Result::Failed;
    }
    std::wstring local_used_path;
    bool used_remote = false;
    upd::Release remote_used;
    auto check_older = [&](const std::string& ver) -> bool {
        if (g_fix && !opt.downgrade && !have.empty() && !ver.empty() && upd::compare_versions(ver, have) < 0) {
            if (older_version)
                *older_version = ver;
            if (installed)
                *installed = have;
            if (resolved) {
                resolved->version = ver;
                resolved->installed = have;
                resolved->pack_path = local_used_path;
                resolved->has_release = used_remote;
                resolved->release = remote_used;
            }
            msg = "SporeCoop " + have + " is installed and the setup has only the older " + ver +
                  ": nothing changed (/downgrade installs it anyway)";
            return true;
        }
        return false;
    };
    upd::Pack pack;
    std::string err;
    if (!opt.pack.empty()) {
        // BUG-1766: explicit /pack:<file> must succeed and must never fall back to or be overridden by GitHub
        if (!upd::read_pack_file(opt.pack, pack, err)) {
            msg = "cannot use " + upd::narrow(opt.pack) + ": " + err;
            return Result::Failed;
        }
        local_used_path = opt.pack;
    } else if (opt.has_pinned_release) {
        // BUG-2183: confirmed downgrade retry bound to an exact remote release (ignores later list refreshes)
        used_remote = true;
        remote_used = opt.pinned_release;
        if (check_older(opt.pinned_release.version))
            return Result::Older;
        if (!upd::download_pack(opt.pinned_release, pack, err, progress)) {
            msg = "download failed: " + err + ". " + kManualInstall;
            return Result::Failed;
        }
    } else if (g_version_pick_fix && !opt.version.empty()) {
        // BUG-1545 / BUG-2179: install the specific version the user chose; check all matching local
        // pack candidates (verifying both header and full pack version) before trying online releases.
        std::string want = opt.version;
        if (!want.empty() && (want[0] == 'v' || want[0] == 'V'))
            want.erase(0, 1);
        bool use_local = false;
        for (const auto& n : upd::match_pack_names(list_pack_names(opt.pack_dir), want)) {
            std::wstring cand = join_root(opt.pack_dir, upd::widen(n).c_str());
            std::string hdr = upd::read_pack_version(cand);
            if (hdr.empty() || !upd::version_matches(hdr, want))
                continue;
            upd::Pack parsed;
            std::string perr;
            if (upd::read_pack_file(cand, parsed, perr) && upd::version_matches(parsed.version, want)) {
                pack = std::move(parsed);
                local_used_path = cand;
                use_local = true;
                break;
            }
        }
        if (!use_local) {
            upd::ReleaseInfo ri = box.get(); // BUG-0077: a copy; the check thread may set the box meanwhile
            upd::Release target;
            bool found = upd::find_release(ri.releases, want, target) ||
                         (ri.ok && upd::find_release({ri.rel}, want, target));
            if (!found) {
                std::vector<upd::Release> list;
                std::string list_err;
                if (upd::list_releases(opt.api, list, list_err)) {
                    ri.releases = list;
                    if (!ri.ok) {
                        if (const upd::Release* def = default_release(list)) {
                            ri.rel = *def;
                            ri.ok = true;
                            ri.err.clear();
                        } else if (!list_err.empty()) {
                            ri.err = list_err;
                        }
                    }
                    ri.done = true;
                    box.merge(ri);
                    found = upd::find_release(list, want, target);
                } else {
                    err = list_err;
                }
            }
            if (!found) {
                if (!ri.releases.empty())
                    msg = "SporeCoop " + want + " was not found among the available GitHub releases. " + kManualInstall;
                else
                    msg = "cannot get SporeCoop " + want + " from GitHub: " + err + ". " + kManualInstall;
                return Result::Failed;
            }
            used_remote = true;
            remote_used = target;
            if (check_older(target.version))
                return Result::Older;
            if (!upd::download_pack(target, pack, err, progress)) {
                msg = "download failed: " + err + ". " + kManualInstall;
                return Result::Failed;
            }
            if (!upd::version_matches(pack.version, want)) {
                msg = "the downloaded pack holds version " + pack.version + " instead of " + want;
                return Result::Failed;
            }
        }
    } else {
        std::wstring lp = local_pack(opt);
        bool have_local = !lp.empty() && upd::read_pack_file(lp, pack, err);
        if (have_local) {
            std::string fname_ver = upd::pack_version_of(upd::narrow(lp));
            if (!fname_ver.empty() && !upd::version_matches(pack.version, fname_ver)) {
                pack = upd::Pack{};
                have_local = false;
            } else {
                local_used_path = lp;
            }
        }
        upd::ReleaseInfo ri = box.get(); // BUG-0077: a copy; the check thread may set the box meanwhile
        if (!have_local || (ri.ok && upd::compare_versions(ri.rel.version, pack.version) > 0)) {
            if (!ri.ok) {
                if (!upd::latest_release(opt.api, ri.rel, err)) {
                    msg = "cannot get SporeCoop from GitHub: " + err + ". " + kManualInstall;
                    return Result::Failed;
                }
                ri.ok = ri.done = true;
                ri.err.clear();
                box.merge(ri); // INF-11: preserve check_thread's releases list if already fetched
            }
            local_used_path.clear();
            used_remote = true;
            remote_used = ri.rel;
            if (check_older(ri.rel.version))
                return Result::Older;
            if (!upd::download_pack(ri.rel, pack, err, progress)) {
                msg = "download failed: " + err + ". " + kManualInstall;
                return Result::Failed;
            }
        }
    }
    // BUG-2183: verify the final pack still matches the confirmed version before applying
    if (!opt.expected_version.empty() && !upd::version_matches(pack.version, opt.expected_version)) {
        msg = "The package version (" + pack.version + ") does not match the confirmed version (" +
              opt.expected_version + "): nothing changed.";
        return Result::Failed;
    }
    // BUG-0094: never an older version over a newer one without the player's yes
    if (check_older(pack.version))
        return Result::Older;
    if (!upd::apply_pack(root, pack, err)) {
        msg = err;
        return Result::Failed;
    }
    upd::cleanup_old(root);
    msg = "SporeCoop " + pack.version + " is installed. Start Spore: the galaxy menu has a Co-op item.";
    return Result::Ok;
}

bool has_sporecoop(const std::wstring& root)
{
    if (root.empty())
        return false;
    std::wstring bin = join_root(root, L"\\SporebinEP1");
    if (!upd::installed_version(root).empty())
        return true;
    if (!g_uninstall_fix)
        return false;
    // BUG-0851 / BUG-1767: a half removed install (the version file gone, or package/symbols/compathub still there)
    std::wstring ch_dir = bin + L"\\mods\\coop_mods\\sporecoop.compathub";
    if (upd::is_loader(bin + L"\\steam_api.dll") || exists(bin + L"\\mods\\coop.dll") ||
        exists(bin + L"\\sporekit.dll") || exists(join_root(root, L"\\Data\\SporeCoop.package")) ||
        exists(ch_dir + L"\\compathub.dll") || exists(ch_dir + L"\\mod.json"))
        return true;
    for (const char* n : upd::kSymbolFiles)
        if (exists(bin + L"\\mods\\sporekit\\symbols\\" + upd::widen(n)))
            return true;
    return false;
}

// the old uninstall (before BUG-0851): no lock, steam_api.dll only when it is the loader, a file that
// cannot be deleted renamed and still "removed", every *.sym deleted
static bool do_uninstall_old(const std::wstring& root, std::string& msg)
{
    upd::apply_pending(root);
    std::wstring bin = root + L"\\SporebinEP1";
    std::wstring sa = bin + L"\\steam_api.dll", orig = bin + L"\\steam_api_orig.dll";
    if (exists(orig) && upd::is_loader(sa)) {
        std::wstring old = sa + SC_OLD_SUFFIX;
        DeleteFileW(old.c_str());
        bool moved = MoveFileExW(sa.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
        if (moved && upd::g_swap_delay_ms > 0) // tests (BUG-0139): a wide window between the two moves
            Sleep((DWORD)upd::g_swap_delay_ms);
        if (!moved || !MoveFileExW(orig.c_str(), sa.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            msg = "cannot restore steam_api.dll (run as administrator? is Spore closed?)";
            return false;
        }
    }
    for (const wchar_t* f : {L"\\sporekit.dll", L"\\mods\\coop.dll", L"\\mods\\sporecoop.version"})
        if (exists(bin + f) && !DeleteFileW((bin + f).c_str()))
            MoveFileExW((bin + f).c_str(), (bin + f + SC_OLD_SUFFIX).c_str(), MOVEFILE_REPLACE_EXISTING); // in use
    WIN32_FIND_DATAW fd;
    std::wstring sym = bin + L"\\mods\\sporekit\\symbols";
    HANDLE h = FindFirstFileW((sym + L"\\*.sym").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do
            DeleteFileW((sym + L"\\" + fd.cFileName).c_str());
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    DeleteFileW((root + L"\\Data\\SporeCoop.package").c_str());
    upd::cleanup_old(root);
    msg = "SporeCoop is removed (your settings and logs in SporebinEP1\\mods are kept).";
    return true;
}

// BUG-0851: the uninstall holds the update lock of the folder (an in-game update of a running
// instance cannot write at the same time), puts the game's own steam_api.dll back also when it is
// missing, deletes only SporeCoop's own files and says so when one of them could not be removed.
bool do_uninstall(const std::wstring& root, std::string& msg)
{
    if (!g_uninstall_fix)
        return do_uninstall_old(root, msg);
    if (!is_game(root)) {
        msg = folder_problem(root);
        return false;
    }
    struct Lock {
        void* h = nullptr;
        bool ok = false;
        ~Lock() { upd::release_update_lock(h); }
    } lock;
    lock.ok = upd::try_update_lock(root, &lock.h);
    if (!lock.ok) {
        msg = "Another SporeCoop update is running in this game folder (an open game or setup): close Spore and "
              "the other setup, then press Uninstall again. Nothing was changed.";
        return false;
    }
    upd::apply_pending(root); // the same thread holds the lock: the swaps an in-game update left run now
    std::wstring bin = join_root(root, L"\\SporebinEP1");
    if (exists(bin + L"\\mods\\sporecoop.pending")) {
        msg = "An in-game update is still waiting for files the game holds open: close Spore, then press "
              "Uninstall again. Nothing was changed.";
        return false;
    }
    std::wstring sa = bin + L"\\steam_api.dll", orig = bin + L"\\steam_api_orig.dll";
    bool sa_loader = false;
    bool sa_there = exists(sa);
    if (sa_there && !upd::inspect_loader(sa, sa_loader)) {
        msg = "cannot read steam_api.dll (is Spore closed? run as administrator?). Nothing was changed.";
        return false;
    }
    if (!sa_there || sa_loader) {
        // the game's own file has to come back from steam_api_orig.dll (BUG-0851: also when steam_api.dll
        // is missing, e.g. removed by an antivirus)
        bool orig_loader = true;
        if (!exists(orig) || !upd::inspect_loader(orig, orig_loader) || orig_loader) {
            msg = "The game's original steam_api.dll (steam_api_orig.dll) is missing or not the game's file, so "
                  "SporeCoop cannot be removed safely. Verify the game files in Steam / GOG Galaxy (or reinstall "
                  "the game), then press Uninstall again. Nothing was changed.";
            return false;
        }
        if (sa_there) {
            // BUG-1763: unique .sporecoop-old backup name if prior .sporecoop-old is mapped in running Spore
            std::wstring old = upd::unique_old_path(sa);
            sc_clear_readonly(old.c_str());
            sc_clear_readonly(sa.c_str());
            bool moved = MoveFileExW(sa.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
            if (moved && upd::g_swap_delay_ms > 0) // tests (BUG-0139): a wide window between the two moves
                Sleep((DWORD)upd::g_swap_delay_ms);
            if (!moved) {
                msg = "cannot restore steam_api.dll (run as administrator? is Spore closed?). Nothing was changed.";
                return false;
            }
            sc_clear_readonly(sa.c_str());
            sc_clear_readonly(orig.c_str());
            if (!MoveFileExW(orig.c_str(), sa.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                sc_clear_readonly(sa.c_str());
                MoveFileExW(old.c_str(), sa.c_str(), MOVEFILE_REPLACE_EXISTING); // the loader back: the game starts
                msg = "cannot restore steam_api.dll (run as administrator? is Spore closed?). Nothing was changed.";
                return false;
            }
        } else {
            sc_clear_readonly(sa.c_str());
            sc_clear_readonly(orig.c_str());
            if (!MoveFileExW(orig.c_str(), sa.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
                msg = "cannot restore steam_api.dll from steam_api_orig.dll (run as administrator?). Nothing was changed.";
                return false;
            }
        }
    }
    // only SporeCoop's own files (BUG-0851: every *.sym was deleted, also a player's or another mod's)
    std::wstring ch_dir = bin + L"\\mods\\coop_mods\\sporecoop.compathub";
    std::vector<std::wstring> files = {bin + L"\\sporekit.dll", bin + L"\\mods\\coop.dll",
                                       join_root(root, L"\\Data\\SporeCoop.package"),
                                       ch_dir + L"\\compathub.dll", ch_dir + L"\\mod.json"};
    for (const char* n : upd::kSymbolFiles)
        files.push_back(bin + L"\\mods\\sporekit\\symbols\\" + upd::widen(n));
    size_t prefix_len = root.size() + ((!root.empty() && (root.back() == L'\\' || root.back() == L'/')) ? 0 : 1);
    std::string failed;
    auto try_delete = [&](const std::wstring& f) {
        sc_clear_readonly(f.c_str());
        if (!DeleteFileW(f.c_str())) {
            DWORD e = GetLastError();
            if (e != ERROR_FILE_NOT_FOUND && e != ERROR_PATH_NOT_FOUND)
                failed += (failed.empty() ? "" : ", ") + upd::narrow(f.size() > prefix_len ? f.substr(prefix_len) : f);
        }
    };
    for (auto& f : files)
        try_delete(f);
    // BUG-1767: delete sporecoop.version ONLY when all earlier deletions succeeded so Uninstall stays enabled
    if (failed.empty())
        try_delete(bin + L"\\mods\\sporecoop.version");
    // INF-11: clean SporeCoop's own orphan .new / .sporecoop-tmp staging files (never wildcard-deleting other mods)
    std::vector<std::wstring> staging_bases = {
        sa,
        bin + L"\\sporekit.dll",
        bin + L"\\mods\\coop.dll",
        bin + L"\\mods\\coop.ini",
        bin + L"\\mods\\sporekit.ini",
        bin + L"\\mods\\sporecoop.version",
        bin + L"\\mods\\sporecoop.pending",
        join_root(root, L"\\Data\\SporeCoop.package"),
        ch_dir + L"\\compathub.dll",
        ch_dir + L"\\mod.json",
    };
    for (const char* n : upd::kSymbolFiles)
        staging_bases.push_back(bin + L"\\mods\\sporekit\\symbols\\" + upd::widen(n));
    for (const auto& base : staging_bases) {
        for (const wchar_t* suf : {L".new", L".sporecoop-tmp"}) {
            std::wstring p = base + suf;
            sc_clear_readonly(p.c_str());
            DeleteFileW(p.c_str());
        }
    }
    // INF-11: clean SporeKit shadow-copied DLLs in mods\.shadow\* and remove the folder when empty
    std::wstring shadow = bin + L"\\mods\\.shadow";
    WIN32_FIND_DATAW sfd;
    HANDLE sh = FindFirstFileW((shadow + L"\\*").c_str(), &sfd);
    if (sh != INVALID_HANDLE_VALUE) {
        do {
            if (sfd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::wstring sf = shadow + L"\\" + sfd.cFileName;
            sc_clear_readonly(sf.c_str());
            DeleteFileW(sf.c_str());
        } while (FindNextFileW(sh, &sfd));
        FindClose(sh);
    }
    RemoveDirectoryW(shadow.c_str());
    upd::cleanup_old(root);
    // Remove bundled CompatHub directory (and parent coop_mods ONLY when completely empty,
    // leaving any user-installed third-party mods under mods\coop_mods\<other> untouched).
    RemoveDirectoryW(ch_dir.c_str());
    RemoveDirectoryW((bin + L"\\mods\\coop_mods").c_str());
    if (!failed.empty()) {
        msg = "The game's steam_api.dll is back, but these files could not be removed (in use? is Spore closed?): " +
              failed + ". Close Spore and press Uninstall again.";
        return false;
    }
    msg = "SporeCoop is removed (your settings and logs in SporebinEP1\\mods are kept).";
    return true;
}

} // namespace inst
