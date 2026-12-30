// The install and uninstall steps of SporeCoopSetup.exe, without the window: used by the setup
// (window and silent mode) and by the Windows unit tests (tests/win_tests.cpp).
#pragma once

#include <functional>
#include <string>
#include <vector>

#include "../updater/winupdate.h"
#include "setup_logic.h"

namespace inst {

struct Options {
    std::wstring pack;          // /pack: a pack file to use; empty = SporeCoop-*.pack in pack_dir
    std::wstring pack_dir;      // the setup's own folder
    std::string api = upd::kLatestUrl;
    std::string version;        // /version: specific version to install (BUG-1545; empty = newest)
    bool downgrade = false;     // /downgrade or the player said yes: a version older than the installed one is fine
    // BUG-2183: immutable downgrade confirmation constraints (populated only on confirmed retry)
    std::string expected_version;
    std::string expected_installed;
    bool has_pinned_release = false;
    upd::Release pinned_release;
};

// BUG-1125 / BUG-1766: the GOG 2016 build is no longer supported (enforced in both GUI and /S)
constexpr const char* kGog2016Sha = "922af7c7908af2614b9caca2ffb1ec2353442022fd124866105724acaa24c26e";

bool is_game(const std::wstring& root); // root\SporebinEP1\SporeApp.exe exists
bool is_gog2016(const std::wstring& root); // root\SporebinEP1\SporeApp.exe matches kGog2016Sha

// BUG-0391: Spore without Galactic Adventures: a SporeBin folder and no SporebinEP1\SporeApp.exe
// (Steam: the base game without the Galactic Adventures DLC)
bool spore_without_ga(const std::wstring& root);
// the game folder for a folder the player chose or typed: itself, or its parent when it is the
// SporeBin or SporebinEP1 folder (old: the parent only when that is a game folder)
std::wstring game_root_of(const std::wstring& picked);
// "" when root is a game folder, else what is wrong, in words for the player
std::string folder_problem(const std::wstring& root);
// the library folders in Steam's steamapps\libraryfolders.vdf ("path" entries; the old format's
// "1", "2", ... entries), backslashes unescaped
std::vector<std::wstring> steam_libraries(const std::string& vdf);
// BUG-0391 (Steam): Galactic Adventures is Steam app 24720 and has its own folder next to base Spore:
// steamapps\common\Spore 24720 (the installdir of steamapps\appmanifest_24720.acf). acf_installdir:
// "installdir" of an appmanifest text; ga_folders: the GA folders a Steam library may hold (the
// installdir first, then "Spore 24720"; not checked to exist)
std::string acf_installdir(const std::string& acf);
std::vector<std::wstring> ga_folders(const std::wstring& library);
// game_root_of, and when that is no game: the Galactic Adventures folder next to it (a sibling
// "Spore 24720" / the GA appmanifest's installdir, or a child of a chosen steamapps\common), else for a
// Spore folder without GA the GA folder of one of these Steam libraries. *note: "Galactic Adventures
// is installed in ...: using that folder." when it switched, else ""
std::wstring resolve_root(const std::wstring& picked, const std::vector<std::wstring>& libraries = {},
                          std::string* note = nullptr);
// the setup's guess among candidate folders: the first game folder, else (BUG-0391) the first Spore
// folder without Galactic Adventures, so the window says that instead of showing nothing
std::wstring pick_game(const std::vector<std::wstring>& candidates);
// what the player can do when GitHub does not answer (BUG-0392)
extern const char* const kManualInstall;

// the pack the setup would use offline: opt.pack, else the matching header-verified SporeCoop-*.pack
// when opt.version is set (BUG-2179), else the newest SporeCoop-*.pack in opt.pack_dir (BUG-0094)
std::wstring local_pack(const Options& opt);
// BUG-2179 / BUG-2180: all header-verified SporeCoop-*.pack versions in pack_dir, newest first
std::vector<std::string> local_pack_versions(const std::wstring& pack_dir);

enum class Result { Ok, Failed, Older };
// Older: the pack is older than the installed version and !opt.downgrade (nothing changed);
// *older_version / *installed tell which (BUG-0094). rel: the release check's result; when it has
// none yet, do_install asks GitHub itself into its own copy and stores it there (BUG-0077).
Result do_install(const std::wstring& root, const Options& opt, upd::ReleaseBox& rel, std::string& msg,
                  const upd::Progress& progress = {}, std::string* older_version = nullptr,
                  std::string* installed = nullptr, ResolvedTarget* resolved = nullptr);
// BUG-0851: refuses a folder that is not a game and a folder whose update lock another update holds or
// that still has an in-game update waiting (nothing changed); puts the game's steam_api.dll back from
// steam_api_orig.dll when the current one is the loader or missing (refuses when the backup is
// missing or is itself the loader); deletes only SporeCoop's files (upd::kSymbolFiles, not every
// *.sym); false with the files' names when one could not be deleted
bool do_uninstall(const std::wstring& root, std::string& msg);
// SporeCoop or a part of it is installed: the version file, the loader, coop.dll or sporekit.dll
// (BUG-0851: the setup offers Uninstall also for a half removed install)
bool has_sporecoop(const std::wstring& root);

// tests: false = the setup's behaviour before BUG-0094 (any pack installed, no downgrade check) and
// BUG-0139 (the window closes during a job); `/oldfix` on the setup's command line
extern bool g_fix;
// tests: false = the folder handling before BUG-0391 (setup `/oldga`, win_tests --old-ga)
extern bool g_ga_fix; // not a lab switch: setup only
// tests: false = the folder handling of the first BUG-0391 fix, before the Steam GA folder "Spore 24720"
// was known (setup `/oldgadir`, win_tests --old-gadir)
extern bool g_ga_dir_fix; // not a lab switch: setup only
// tests: false = the uninstall before BUG-0851 (setup `/olduninstall`, win_tests --old-uninstall)
extern bool g_uninstall_fix; // not a lab switch: setup only
// tests: false = the installer before BUG-1545 (no version selection: always latest / local pack; setup `/oldverpick`, win_tests --old-verpick)
extern bool g_version_pick_fix; // not a lab switch: setup only

// BUG-2184: newest verified non-prerelease in `list`, or nullptr when no verified stable release is known
const upd::Release* default_release(const std::vector<upd::Release>& list);

} // namespace inst
