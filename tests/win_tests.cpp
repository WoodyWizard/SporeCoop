// Windows-side unit tests: the file handling of the updater and of received worlds against the
// real Win32 file API (Wine in a lane's bottle: tools/tests/win_unit.py; or Windows). Each test
// works in its own folder under %TEMP%. `win_tests.exe --old` switches the fixes off: every
// check of a fixed bug must then fail.
#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <windows.h>

#include <algorithm>
#include <cstdio>
#include <mutex>
#include <string>
#include <vector>

#include "../installer/install.h"
#include "../installer/setup_logic.h"
#include "../mods/coop/slotfs.h"
#include "../sporekit/display_logic.h"
#include "../sporekit/inifile.h"
#include "../updater/pending.h"
#include "../updater/sha256.h"
#include "../updater/winupdate.h"

static int g_fail;
#define CHECK(c)                                                    \
    do {                                                            \
        if (!(c)) {                                                 \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);   \
            g_fail++;                                               \
        }                                                           \
    } while (0)

static std::wstring g_tmp;
static bool g_old;          // --old
static std::wstring g_bat;  // --bat <install.bat to test> (tools/tests/win_unit.py)
static std::wstring g_ubat; // --ubat <uninstall.bat to test> (win_unit.py)
static std::wstring g_excl; // --exclude <installer/ini.exclude>
static std::wstring g_steam; // --steam <a real Steam folder, read only> (win_unit.py: the user's, if any)
static bool g_close_wait_fix = true; // --old-closewait: the old final close of test_setup_close (BUG-0853)
static std::wstring g_setup; // --setup <SporeCoopSetup.exe to test> (default: the one next to win_tests.exe)

static bool exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

static void put(const std::wstring& p, const std::string& text)
{
    for (size_t q = g_tmp.size() + 1; q < p.size(); q++)
        if (p[q] == L'\\')
            CreateDirectoryW(p.substr(0, q).c_str(), nullptr);
    HANDLE f = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    DWORD w;
    WriteFile(f, text.data(), (DWORD)text.size(), &w, nullptr);
    CloseHandle(f);
}

static std::string get(const std::wstring& p)
{
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return "<missing>";
    char b[4096];
    DWORD got = 0;
    ReadFile(f, b, sizeof b, &got, nullptr);
    CloseHandle(f);
    return std::string(b, got);
}

static void rmtree(const std::wstring& d)
{
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((d + L"\\*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            std::wstring n = fd.cFileName;
            if (n == L"." || n == L"..")
                continue;
            std::wstring p = d + L"\\" + n;
            SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                rmtree(p);
            else
                DeleteFileW(p.c_str());
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    RemoveDirectoryW(d.c_str());
}

static std::wstring fresh_dir(const wchar_t* name)
{
    std::wstring d = g_tmp + L"\\" + name;
    rmtree(d);
    CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

// BUG-0114: only the updater's own backups are removed, never the player's *.old files
static void test_cleanup_old()
{
    printf("updater: cleanup_old keeps the player's *.old files\n");
    std::wstring g = fresh_dir(L"cleanup");
    put(g + L"\\SporebinEP1\\SporeApp.exe.old", "player's backup");
    put(g + L"\\Data\\keep.old", "another mod");
    put(g + L"\\SporebinEP1\\mods\\othermod.ini.old", "another mod");
    put(g + L"\\SporebinEP1\\steam_api.dll.old", "the player's own steam_api backup (not our loader)");
    put(g + L"\\SporebinEP1\\sporekit.dll.sporecoop-old", "ours");
    put(g + L"\\SporebinEP1\\mods\\coop.dll.sporecoop-old", "ours");
    put(g + L"\\SporebinEP1\\mods\\coop.dll.old", "ours, from a version before the fix");
    put(g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym.old", "ours, old version");
    put(g + L"\\Data\\SporeCoop.package.sporecoop-old", "ours");
    upd::cleanup_old(g);
    CHECK(exists(g + L"\\SporebinEP1\\SporeApp.exe.old"));
    CHECK(exists(g + L"\\Data\\keep.old"));
    CHECK(exists(g + L"\\SporebinEP1\\mods\\othermod.ini.old"));
    CHECK(exists(g + L"\\SporebinEP1\\steam_api.dll.old"));
    CHECK(!exists(g + L"\\SporebinEP1\\sporekit.dll.sporecoop-old") || !upd::g_old_suffix_fix);
    CHECK(!exists(g + L"\\SporebinEP1\\mods\\coop.dll.sporecoop-old") || !upd::g_old_suffix_fix);
    CHECK(!exists(g + L"\\SporebinEP1\\mods\\coop.dll.old"));
    CHECK(!exists(g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym.old"));
    CHECK(!exists(g + L"\\Data\\SporeCoop.package.sporecoop-old") || !upd::g_old_suffix_fix);
}

// BUG-0089 (in apply_pack too) and the backup name: a pack replaces a file, the backup is ours
static void test_apply_pack()
{
    printf("updater: apply_pack backups and a file listed twice\n");
    std::wstring g = fresh_dir(L"apply");
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    put(g + L"\\SporebinEP1\\mods\\coop.dll", "ORIGINAL");
    put(g + L"\\SporebinEP1\\mods\\coop.dll.old", "player's backup");
    upd::Pack p;
    p.version = "9";
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'N', '1'}});
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'N', '2'}});
    std::string err;
    bool ok = upd::apply_pack(g, p, err);
    CHECK(!ok); // a file listed twice: nothing installed
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll") == "ORIGINAL");
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll.old") == "player's backup");
    p.files.pop_back();
    CHECK(upd::apply_pack(g, p, err));
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll") == "N1");
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll.old") == "player's backup");
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll.sporecoop-old") == "ORIGINAL");
}

// BUG-0242: "coop.dll" and "coop.dll." are one file on Windows: the second entry moved the first
// entry's new file to its own backup and the rollback ended with the original gone
static void test_apply_rollback()
{
    printf("updater: a rollback with two names of one file, and the rollback itself (BUG-0242)\n");
    std::wstring g = fresh_dir(L"rollback");
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    put(g + L"\\SporebinEP1\\mods\\coop.dll", "ORIGINAL");
    put(g + L"\\SporebinEP1\\sporekit.dll", "KIT");
    upd::Pack p;
    p.version = "9";
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'N', '1'}});
    p.files.push_back({"SporebinEP1/mods/coop.dll.", 0, {'N', '2'}});
    p.files.push_back({"SporebinEP1/sporekit.dll", 0, {'N', '3'}});
    std::string err;
    upd::g_fail_swap_at = 3;
    bool ok = upd::apply_pack(g, p, err);
    std::string after = get(g + L"\\SporebinEP1\\mods\\coop.dll");
    printf("  two names: apply=%d (%s), coop.dll='%s'\n", ok, err.c_str(), after.c_str());
    CHECK(!ok && after == "ORIGINAL");
    // the hook itself: no duplicates, the second swap fails, every original is back
    put(g + L"\\SporebinEP1\\mods\\coop.dll", "ORIGINAL");
    p.files.erase(p.files.begin() + 1);
    upd::g_fail_swap_at = 2;
    ok = upd::apply_pack(g, p, err);
    upd::g_fail_swap_at = 0;
    CHECK(!ok && get(g + L"\\SporebinEP1\\mods\\coop.dll") == "ORIGINAL" &&
          get(g + L"\\SporebinEP1\\sporekit.dll") == "KIT");
}

// BUG-0243: a new start of coop.dll (hot reload, a second instance) ran cleanup_old while an update
// in the same folder was swapping files: the backups its rollback needed were gone
struct ApplyJob {
    std::wstring g;
    upd::Pack p;
    bool ok = true;
    std::string err;
};
static DWORD WINAPI apply_job(void* a)
{
    auto* j = (ApplyJob*)a;
    j->ok = upd::apply_pack(j->g, j->p, j->err);
    return 0;
}

static void test_update_lock()
{
    printf("updater: no cleanup_old under a running update (BUG-0243)\n");
    std::wstring g = fresh_dir(L"lock");
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    put(g + L"\\SporebinEP1\\mods\\sporecoop.version", "V1");
    put(g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\x.sym", "SYM1");
    put(g + L"\\Data\\SporeCoop.package", "PKG1");
    ApplyJob j;
    j.g = g;
    j.p.version = "9";
    j.p.files.push_back({"SporebinEP1/mods/sporecoop.version", 0, {'V', '2'}});
    j.p.files.push_back({"SporebinEP1/mods/sporekit/symbols/x.sym", 0, {'S', '2'}});
    j.p.files.push_back({"Data/SporeCoop.package", 0, {'P', '2'}});
    upd::g_swap_delay_ms = 1500;
    upd::g_swap_delay_file = "SporebinEP1/mods/sporecoop.version";
    upd::g_fail_swap_at = 3; // the third swap fails: the rollback needs the first file's backup
    HANDLE t = CreateThread(nullptr, 0, apply_job, &j, 0, nullptr);
    Sleep(800);
    upd::cleanup_old(g); // the new image's start
    WaitForSingleObject(t, 20000);
    CloseHandle(t);
    upd::g_swap_delay_ms = 0;
    upd::g_swap_delay_file.clear();
    upd::g_fail_swap_at = 0;
    std::string v = get(g + L"\\SporebinEP1\\mods\\sporecoop.version");
    printf("  apply=%d (%s), sporecoop.version='%s' x.sym='%s'\n", j.ok, j.err.c_str(), v.c_str(),
           get(g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\x.sym").c_str());
    CHECK(!j.ok && v == "V1" && get(g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\x.sym") == "SYM1");
    // the next start (no update running) removes the backups as before
    upd::cleanup_old(g);
    CHECK(!exists(g + L"\\SporebinEP1\\mods\\sporecoop.version.sporecoop-old"));
}

// BUG-0150: a deferred file whose swap fails at the next start stays listed and is applied later
static void test_pending()
{
    printf("updater: apply_pending keeps an entry whose swap failed\n");
    std::wstring g = fresh_dir(L"pending");
    std::wstring pkg = g + L"\\Data\\SporeCoop.package", list = g + L"\\SporebinEP1\\mods\\sporecoop.pending";
    put(pkg, "OLD");
    put(pkg + L".new", "NEW");
    put(g + L"\\SporebinEP1\\mods\\coop.dll.new", "NEWDLL");
    put(g + L"\\SporebinEP1\\mods\\coop.dll", "OLDDLL");
    put(list, "Data/SporeCoop.package\nSporebinEP1/mods/coop.dll\n");
    // another instance of the game holds the package (no sharing at all)
    HANDLE hold = CreateFileW(pkg.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    upd::apply_pending(g);
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.dll") == "NEWDLL");
    CloseHandle(hold);
    CHECK(exists(list));
    CHECK(get(list) == "Data/SporeCoop.package\n");
    upd::apply_pending(g); // the start after that
    CHECK(get(pkg) == "NEW");
    CHECK(!exists(pkg + L".new"));
    CHECK(!exists(list));
}

// BUG-1019: apply_pack kept only the first 4096 bytes of an older sporecoop.pending when it deferred another file
static std::string get_all(const std::wstring& p); // below

static void test_pending_long()
{
    printf("updater: apply_pack adds a deferred file to the whole pending list (BUG-1019)\n");
    std::wstring g = fresh_dir(L"pendlong");
    std::wstring list = g + L"\\SporebinEP1\\mods\\sporecoop.pending", dll = g + L"\\SporebinEP1\\mods\\coop.dll";
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    put(dll, "OLDDLL");
    std::string old; // an older list of about 5000 bytes: 100 lines of 50 bytes, the last one coop.dll itself
    for (int i = 0; i < 99; i++) {
        char ln[64];
        snprintf(ln, sizeof ln, "SporebinEP1/mods/sporekit/symbols/entry-%03d.sym\n", i);
        old += ln;
    }
    old += "SporebinEP1/mods/coop.dll\n";
    put(list, old);
    upd::Pack p;
    p.version = "9";
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'N', 'E', 'W'}});
    // the running game holds coop.dll: the swap waits for the next start
    HANDLE hold = CreateFileW(dll.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    std::string err;
    int pending = 0;
    bool ok = upd::apply_pack(g, p, err, &pending);
    CloseHandle(hold);
    std::string now = get_all(list);
    int lines = 0, dll_lines = 0;
    for (size_t i = 0; i < now.size();) {
        size_t e = now.find('\n', i);
        std::string ln = now.substr(i, (e == std::string::npos ? now.size() : e) - i);
        lines += !ln.empty();
        dll_lines += ln == "SporebinEP1/mods/coop.dll";
        i = e == std::string::npos ? now.size() : e + 1;
    }
    printf("  apply=%d (%s) deferred=%d, the list: %u bytes, %d lines (%d of coop.dll), was %u bytes\n", ok, err.c_str(),
           pending, (unsigned)now.size(), lines, dll_lines, (unsigned)old.size());
    CHECK(ok && pending == 1);
    CHECK(now.compare(0, old.size(), old) == 0); // every older line kept whole
    CHECK(lines == 100 && dll_lines == 1);       // coop.dll listed once
}

// INF-04: apply_pack must remove stale <target>.new files and prune directly placed targets from
// sporecoop.pending so loader.c cannot silently downgrade them on next boot.
static void test_apply_pack_prunes_stale_pending()
{
    printf("updater: apply_pack prunes stale .new and sporecoop.pending for placed files (INF-04)\n");
    std::wstring g = fresh_dir(L"inf04_stale");
    std::wstring dll = g + L"\\SporebinEP1\\mods\\coop.dll";
    std::wstring pkg = g + L"\\Data\\SporeCoop.package";
    std::wstring list = g + L"\\SporebinEP1\\mods\\sporecoop.pending";
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    put(dll, "V1");
    put(pkg, "PKG1");

    // Case 1: partial pack places coop.dll directly; unrelated Data/SporeCoop.package stays pending.
    put(dll + L".new", "STALE_V15");
    put(pkg + L".new", "KEEP_PKG15");
    put(list, "SporebinEP1/mods/coop.dll\nData/SporeCoop.package\n");
    upd::Pack p1;
    p1.version = "2.0.0";
    p1.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'V', '2'}});
    std::string err;
    int pending = -1;
    CHECK(upd::apply_pack(g, p1, err, &pending) && pending == 0);
    CHECK(get(dll) == "V2");
    CHECK(!exists(dll + L".new"));
    CHECK(exists(pkg + L".new"));
    CHECK(get(list) == "Data/SporeCoop.package\n");
    upd::apply_pending(g); // simulates next launch loader.c::sc_apply_pending
    CHECK(get(dll) == "V2"); // must NOT be downgraded to STALE_V15
    CHECK(get(pkg) == "KEEP_PKG15");
    CHECK(!exists(list));

    // Case 2: full pack places every pending file directly (mixed case + backslash entry in pending list).
    put(dll + L".new", "STALE_V25");
    put(pkg + L".new", "STALE_PKG25");
    put(list, "sporebinep1\\mods\\coop.dll\r\nDATA\\SporeCoop.package\r\n");
    upd::Pack p2;
    p2.version = "3.0.0";
    p2.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'V', '3'}});
    p2.files.push_back({"Data/SporeCoop.package", 0, {'P', '3'}});
    pending = -1;
    CHECK(upd::apply_pack(g, p2, err, &pending) && pending == 0);
    CHECK(get(dll) == "V3" && get(pkg) == "P3");
    CHECK(!exists(dll + L".new") && !exists(pkg + L".new") && !exists(list));
    upd::apply_pending(g);
    CHECK(get(dll) == "V3" && get(pkg) == "P3");

    // Case 3: mixed pack (coop.dll placed directly, package locked and deferred).
    put(dll + L".new", "STALE_V35");
    put(list, "SporebinEP1/mods/coop.dll\n");
    HANDLE hold = CreateFileW(pkg.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    upd::Pack p3;
    p3.version = "4.0.0";
    p3.files.push_back({"SporebinEP1/mods/coop.dll", 0, {'V', '4'}});
    p3.files.push_back({"Data/SporeCoop.package", 0, {'P', '4'}});
    pending = -1;
    CHECK(upd::apply_pack(g, p3, err, &pending) && pending == 1);
    CloseHandle(hold);
    CHECK(get(dll) == "V4" && !exists(dll + L".new"));
    CHECK(exists(pkg + L".new") && get(list) == "Data/SporeCoop.package\n");
    upd::apply_pending(g);
    CHECK(get(dll) == "V4" && get(pkg) == "P4" && !exists(list));
}

// BUG-0035, BUG-0087, BUG-0105: where a received world goes and how it is written
static std::vector<slotfs::File> world(const char* planet, const char* data)
{
    std::vector<slotfs::File> v;
    v.push_back({std::string(planet) + ".spo", std::vector<uint8_t>(data, data + strlen(data))});
    v.push_back({"stars.db", std::vector<uint8_t>(data, data + strlen(data))});
    v.push_back({"sub/x.pkp", std::vector<uint8_t>(data, data + strlen(data))});
    return v;
}

static bool wr(const std::wstring& slot, const std::vector<slotfs::File>& w, const char* host, const char* planet,
               uint32_t id, std::string& err)
{
    std::vector<const slotfs::File*> v;
    for (auto& f : w)
        v.push_back(&f);
    return slotfs::write(slot, v, host, planet, id, err);
}

static std::wstring lower(std::wstring s)
{
    for (auto& c : s)
        c = towlower(c);
    return s;
}

// Use the volume's actual short name (e.g. VERYLO~1.SPO on NTFS). With
// 8.3 generation disabled, a case alias still tests exclusive creation.
static void test_slot_alias()
{
    std::wstring games = fresh_dir(L"alias") + L"\\Games";
    CHECK(CreateDirectoryW(games.c_str(), nullptr));
    std::wstring slot = games + L"\\Game1";
    std::string err;
    CHECK(wr(slot, world("Terra", "old"), "Host", "Terra", 1, err));
    auto probe = games + L"\\VeryLongPlanet.spo";
    put(probe, "probe");
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW(probe.c_str(), &fd);
    CHECK(h != INVALID_HANDLE_VALUE);
    if (h != INVALID_HANDLE_VALUE)
        FindClose(h);
    std::string alias = fd.cAlternateFileName[0] ? slotfs::narrow(fd.cAlternateFileName) : "VERYLONGPLANET.SPO";
    printf("world: staged file alias %s and marker collision\n", alias.c_str());
    for (const auto& rel : {alias, std::string("sporecoop.txt")}) {
        auto files = world("VeryLongPlanet", "new");
        files.push_back({rel, {'b', 'a', 'd'}});
        err.clear();
        CHECK(!wr(slot, files, "Host", "VeryLongPlanet", 2, err) && !err.empty());
        CHECK(get(slot + L"\\Terra.spo") == "old");
        CHECK(slotfs::marker(slot).planet == "Terra");
    }
}

static void test_slot_busy()
{
    printf("world: the slot the game plays is never moved or written (BUG-0035)\n");
    std::wstring games = fresh_dir(L"busy") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    auto w = world("Terra", "A1");
    std::wstring s0 = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(wr(s0, w, "Alice", "Terra", 0x11, err));
    // the guest loads that slot by hand (auto_load_world=0) and plays it; the host shares again
    put(s0 + L"\\guest-progress.txt", "the guest's game");
    auto w2 = world("Terra", "A2");
    std::wstring s1 = slotfs::pick(games, lower(s0), "Alice", "Terra", "Terra.spo", true, note);
    CHECK(!s1.empty());
    CHECK(lower(s1) != lower(s0));
    if (!s1.empty() && lower(s1) != lower(s0))
        CHECK(wr(s1, w2, "Alice", "Terra", 0x22, err));
    CHECK(get(s0 + L"\\Terra.spo") == "A1");
    CHECK(get(s0 + L"\\guest-progress.txt") == "the guest's game");
    CHECK(get(s1 + L"\\Terra.spo") == "A2");
    // the next share while the guest still plays s0: s1 is updated, s0 still untouched
    std::wstring s2 = slotfs::pick(games, lower(s0), "Alice", "Terra", "Terra.spo", true, note);
    CHECK(lower(s2) == lower(s1));
}

static void test_slot_match()
{
    printf("world: a slot is reused only for the same host world and replaced entirely (BUG-0087)\n");
    std::wstring games = fresh_dir(L"match") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    std::wstring a = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(wr(a, world("Terra", "A"), "Alice", "Terra", 1, err));
    std::wstring b = slotfs::pick(games, L"", "Bob", "Vulcan", "Vulcan.spo", true, note);
    CHECK(lower(a) != lower(b));
    if (lower(a) != lower(b))
        CHECK(wr(b, world("Vulcan", "B"), "Bob", "Vulcan", 2, err));
    CHECK(get(a + L"\\Terra.spo") == "A");
    CHECK(!exists(b + L"\\Terra.spo"));
    // the same host world again: its slot, with no file of the old copy left
    put(a + L"\\Oldplanet.spo", "an old planet of that slot");
    std::wstring a2 = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(lower(a2) == lower(a));
    CHECK(wr(a2, world("Terra", "A3"), "Alice", "Terra", 3, err));
    CHECK(get(a + L"\\Terra.spo") == "A3");
    CHECK(!exists(a + L"\\Oldplanet.spo") || !slotfs::g_write_fix);
}

static void test_slot_write_fails()
{
    printf("world: a world whose files could not all be written is not kept (BUG-0105)\n");
    std::wstring games = fresh_dir(L"wfail") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    std::wstring a = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(wr(a, world("Terra", "A"), "Alice", "Terra", 1, err));
    // a file of the slot is held open by another program (antivirus, backup tool)
    HANDLE hold = CreateFileW((a + L"\\stars.db").c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    err.clear();
    bool ok = wr(a, world("Terra", "NEW"), "Alice", "Terra", 2, err);
    CloseHandle(hold);
    // Windows refuses to move a folder with a file open in it: the write fails and says why; Wine
    // moves it. Either way the slot holds one whole world, never a mix of both.
    CHECK(ok || !err.empty());
    printf("  held file: write %s (%s)\n", ok ? "succeeded" : "refused", err.c_str());
    CHECK(get(a + L"\\Terra.spo") == get(a + L"\\stars.db"));
    // a file that cannot be created (a name Windows refuses): the world is not written at all
    std::wstring b = slotfs::pick(games, L"", "Bob", "Vulcan", "Vulcan.spo", true, note);
    auto bad = world("Vulcan", "B");
    bad.push_back({"sub/a\x01:b", {1}});
    err.clear();
    CHECK(!wr(b, bad, "Bob", "Vulcan", 3, err));
    CHECK(!exists(b + L"\\sporecoop.txt"));
}

// BUG-0848: the staged folder's final move into the slot meets a file held for a moment (Windows: a
// scanner opens a fresh file without FILE_SHARE_DELETE and MoveFileW fails with error 5). Wine
// moves a folder with an open file in it (test_slot_write_fails), so besides holding a real handle
// the test makes the move fail with ERROR_ACCESS_DENIED for the same 150 ms
// (slotfs::g_test_move_denied_until), as Windows does.
static HANDLE g_move_hold;
static DWORD WINAPI release_after(void* ms)
{
    Sleep((DWORD)(uintptr_t)ms);
    if (g_move_hold != INVALID_HANDLE_VALUE)
        CloseHandle(g_move_hold);
    g_move_hold = INVALID_HANDLE_VALUE;
    return 0;
}

static void test_staged_move()
{
    printf("world: the staged world's move into the slot survives a file held for a moment (BUG-0848)\n");
    std::wstring games = fresh_dir(L"stagedmove") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    std::wstring a = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(wr(a, world("Terra", "A1"), "Alice", "Terra", 1, err));
    // 1. held for 150 ms, then free: the world is stored
    HANDLE th = nullptr;
    slotfs::g_test_before_move = [&](const std::wstring& tmp) {
        g_move_hold = CreateFileW((tmp + L"\\Terra.spo").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        slotfs::g_test_move_denied_until = GetTickCount64() + 150;
        th = CreateThread(nullptr, 0, release_after, (void*)(uintptr_t)150, 0, nullptr);
    };
    err.clear();
    unsigned retries = slotfs::g_move_retries;
    bool ok = wr(a, world("Terra", "A2"), "Alice", "Terra", 2, err);
    if (th) {
        WaitForSingleObject(th, 5000);
        CloseHandle(th);
    }
    printf("  held 150 ms: %s (%s), moves tried again %u\n", ok ? "stored" : "refused", err.c_str(),
           slotfs::g_move_retries - retries);
    CHECK(ok);
    CHECK(get(a + L"\\Terra.spo") == "A2" && get(a + L"\\stars.db") == "A2");
    CHECK(get(a + L"\\sporecoop.txt").find("host Alice\n") != std::string::npos);
    // 2. held for good: refused with the error, the old world stays whole, nothing staged left behind
    slotfs::g_test_before_move = [&](const std::wstring&) { slotfs::g_test_move_denied_until = GetTickCount64() + 60000; };
    err.clear();
    ok = wr(a, world("Terra", "A3"), "Alice", "Terra", 3, err);
    slotfs::g_test_move_denied_until = 0;
    slotfs::g_test_before_move = nullptr;
    printf("  held for good: %s (%s)\n", ok ? "stored" : "refused", err.c_str());
    CHECK(!ok && err.find("error 5") != std::string::npos);
    std::string keep = slotfs::g_staged_move_fix ? "A2" : "A1"; // (--old: step 1 failed, A1 stayed)
    CHECK(get(a + L"\\Terra.spo") == keep && get(a + L"\\stars.db") == keep && get(a + L"\\sub\\x.pkp") == keep);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((games + L"-sporecoop-tmp\\*").c_str(), &fd);
    int left = 0;
    if (h != INVALID_HANDLE_VALUE) {
        do
            left += wcscmp(fd.cFileName, L".") && wcscmp(fd.cFileName, L"..");
        while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    CHECK(left == 0);
}

// BUG-0847: the host's share reads every file of the slot; one it cannot open (Windows: a scanner
// holds it without share access, or the game is still writing it) fails the share, it is not left out
static void test_share_collect()
{
    printf("world: a share fails when a file of the save cannot be read, never sends the rest (BUG-0847)\n");
    std::wstring slot = fresh_dir(L"collect") + L"\\Game0";
    put(slot + L"\\Terra.spo", "planet");
    put(slot + L"\\stars.db", "stars");
    put(slot + L"\\sub\\x.pkp", "sub file");
    put(slot + L"\\sporecoop.txt", "host_slot 1\n");
    std::vector<slotfs::File> files;
    std::string err;
    CHECK(slotfs::collect(slot, files, err));
    CHECK(files.size() == 3); // the marker is not sent
    size_t bytes = 0;
    bool sub = false;
    for (auto& f : files) {
        bytes += f.data.size();
        sub |= f.rel == "sub/x.pkp" && std::string(f.data.begin(), f.data.end()) == "sub file";
    }
    CHECK(bytes == 6 + 5 + 8 && sub);
    // a file held without share access
    HANDLE hold = CreateFileW((slot + L"\\sub\\x.pkp").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    files.clear();
    err.clear();
    bool ok = slotfs::collect(slot, files, err);
    printf("  held file: %s, %u files (%s)\n", ok ? "collected" : "refused", (unsigned)files.size(), err.c_str());
    CHECK(!ok && files.empty() && err.find("sub/x.pkp") != std::string::npos);
    CloseHandle(hold);
    // free again: the share goes out whole
    files.clear();
    err.clear();
    CHECK(slotfs::collect(slot, files, err) && files.size() == 3);
}

static int count_same_host(const std::wstring& games, const char* host)
{
    int n = 0;
    for (int k = 0; k < 64; k++) {
        std::string m = get(games + L"\\Game" + std::to_wstring(k) + L"\\sporecoop.txt");
        if (m.find(std::string("host ") + host + "\n") != std::string::npos)
            n++;
    }
    return n;
}

// BUG-0254: the old copy of the host's world cannot be replaced (Windows: a file in it is open by
// another program; slotfs::g_test_fail_replace makes Wine refuse the same way)
static void test_slot_fallback()
{
    printf("world: a slot that cannot be replaced gives way to another slot, tidied later (BUG-0254)\n");
    std::wstring games = fresh_dir(L"fallback") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    auto files = [](const std::vector<slotfs::File>& w) {
        std::vector<const slotfs::File*> v;
        for (auto& f : w)
            v.push_back(&f);
        return v;
    };
    std::wstring a = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", true, note);
    CHECK(wr(a, world("Terra", "A1"), "Alice", "Terra", 1, err));
    // the guest plays a save of its own (busy, never chosen)
    std::wstring own = games + L"\\Game5";
    put(own + L"\\Mine.spo", "the guest's own game");
    slotfs::g_test_held = lower(a);
    auto w2 = world("Terra", "A2");
    std::wstring slot = slotfs::pick(games, lower(own), "Alice", "Terra", "Terra.spo", true, note);
    CHECK(lower(slot) == lower(a));
    bool moved = false;
    err.clear();
    bool ok = slotfs::write_or_fallback(games, slot, lower(own), files(w2), "Alice", "Terra", "Terra.spo", 2, err, moved);
    printf("  held slot: %s, moved %d (%s)\n", ok ? "written" : "refused", (int)moved, err.c_str());
    CHECK(ok && moved);
    CHECK(lower(slot) != lower(a) && lower(slot) != lower(own));
    CHECK(get(slot + L"\\Terra.spo") == "A2");
    CHECK(get(slot + L"\\sporecoop.txt").find("host Alice\n") != std::string::npos);
    CHECK(get(a + L"\\Terra.spo") == "A1"); // the held copy unchanged
    CHECK(get(own + L"\\Mine.spo") == "the guest's own game");
    slotfs::g_test_held.clear();
    // the hold is released: the next share writes the lowest same-host slot and tidies the extra copy
    std::wstring s3 = slotfs::pick(games, lower(own), "Alice", "Terra", "Terra.spo", true, note);
    err.clear();
    CHECK(slotfs::write_or_fallback(games, s3, lower(own), files(world("Terra", "A3")), "Alice", "Terra", "Terra.spo", 3, err, moved));
    CHECK(count_same_host(games, "Alice") == 1);
    CHECK(get(s3 + L"\\Terra.spo") == "A3");
    CHECK(get(own + L"\\Mine.spo") == "the guest's own game");
}

// the file's last write time moved by `seconds` (a save made later than the copy was received)
static void shift_write_time(const std::wstring& p, int seconds)
{
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart += (LONGLONG)seconds * 10000000ll;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (h != INVALID_HANDLE_VALUE) {
        SetFileTime(h, nullptr, nullptr, &ft);
        CloseHandle(h);
    }
}

// BUG-1434: a co-op copy that holds the player's own progress (it hosted or played alone from it) is the player's: a
// later share of the same host world never reuses, replaces, deletes or tidies it
static void test_slot_own_progress()
{
    printf("world: a co-op copy with the player's own progress is never replaced or tidied by a later share (BUG-1434)\n");
    std::wstring games = fresh_dir(L"ownsave") + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    auto files = [](const std::vector<slotfs::File>& w) {
        std::vector<const slotfs::File*> v;
        for (auto& f : w)
            v.push_back(&f);
        return v;
    };
    // 1. Alice's world (her whole galaxy: Terra and an old planet) into the guest's co-op slot
    auto w1 = world("Terra", "A1");
    w1.push_back({"Oldplanet.spo", {'o', 'l', 'd'}});
    std::wstring a = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", false, note);
    CHECK(wr(a, w1, "Alice", "Terra", 1, err));
    CHECK(!slotfs::own_progress(a));
    // 2. the players swap roles: the guest hosts Terra from the copy and saves there
    put(a + L"\\Terra.spo", "my own progress as the host");
    CHECK(slotfs::mark_own(a, "Terra"));
    slotfs::Marker m = slotfs::marker(a);
    CHECK(m.coop && m.own && m.host == "Alice" && m.planet == "Terra");
    CHECK(slotfs::own_progress(a));
    // 3. Alice hosts Terra again (from her own older save) and shares: the copy stays, the world goes elsewhere
    bool moved = false;
    std::wstring s2 = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", false, note);
    printf("  share 2 goes into %ls (the copy with own progress: %ls)\n", s2.c_str(), a.c_str());
    CHECK(!s2.empty() && lower(s2) != lower(a));
    err.clear();
    CHECK(slotfs::write_or_fallback(games, s2, L"", files(world("Terra", "A2")), "Alice", "Terra", "Terra.spo", 2, err, moved));
    CHECK(get(a + L"\\Terra.spo") == "my own progress as the host"); // not deleted, not tidied away
    CHECK(get(s2 + L"\\Terra.spo") == "A2");
    // 4. the same with a planet started from the copy (Oldplanet: the report's case) in a slot of an older version
    //    (no own_save line): a planet other than the marker's saved after the copy came
    std::wstring b = s2;
    put(b + L"\\Oldplanet.spo", "an old planet of Alice's played on as the host");
    shift_write_time(b + L"\\Oldplanet.spo", 60);
    CHECK(!slotfs::marker(b).own && slotfs::own_progress(b));
    std::wstring s3 = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", false, note);
    CHECK(!s3.empty() && lower(s3) != lower(a) && lower(s3) != lower(b));
    err.clear();
    CHECK(slotfs::write_or_fallback(games, s3, L"", files(world("Terra", "A3")), "Alice", "Terra", "Terra.spo", 3, err, moved));
    CHECK(get(b + L"\\Oldplanet.spo") == "an old planet of Alice's played on as the host");
    CHECK(get(a + L"\\Terra.spo") == "my own progress as the host");
    // 5. a guest's own save of the marker's planet (it plays the host's world as a guest): still a plain copy
    put(s3 + L"\\Terra.spo", "the guest's save of Alice's world");
    shift_write_time(s3 + L"\\Terra.spo", 60);
    CHECK(!slotfs::own_progress(s3));
    std::wstring s4 = slotfs::pick(games, L"", "Alice", "Terra", "Terra.spo", false, note);
    CHECK(lower(s4) == lower(s3)); // reused as before: no copy per share
    // 6. a guard: a write straight into the copy with own progress keeps the old copy in the backup folder
    err.clear();
    CHECK(wr(a, world("Terra", "A4"), "Alice", "Terra", 4, err));
    printf("  the old copy kept in %ls\n", slotfs::g_kept_backup.c_str());
    CHECK(!slotfs::g_kept_backup.empty() && get(slotfs::g_kept_backup + L"\\Terra.spo") == "my own progress as the host");
}

static void set_age(const std::wstring& dir, int seconds)
{
    HANDLE h = CreateFileW(dir.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u;
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    u.QuadPart -= (ULONGLONG)seconds * 10000000ull;
    ft.dwLowDateTime = u.LowPart;
    ft.dwHighDateTime = u.HighPart;
    if (h != INVALID_HANDLE_VALUE) {
        SetFileTime(h, &ft, nullptr, nullptr);
        CloseHandle(h);
    }
}

static DWORD WINAPI busy_writer(void* p)
{
    auto* games = (std::wstring*)p;
    std::string e;
    slotfs::WriteFail why = slotfs::WriteFail::None;
    std::vector<slotfs::File> w = world("Terra", "B");
    std::vector<const slotfs::File*> v;
    for (auto& f : w)
        v.push_back(&f);
    bool ok = slotfs::write(*games + L"\\Game1", v, "Bob", "Terra", 2, e, &why);
    return ok ? 0 : (DWORD)why;
}

// BUG-0254: folders left in Games-sporecoop-tmp by writes that were interrupted
static void test_slot_leftovers()
{
    printf("world: leftovers of interrupted writes are tidied, an old world is never lost (BUG-0254)\n");
    std::wstring root = fresh_dir(L"leftover"), games = root + L"\\Games", tmp = games + L"-sporecoop-tmp",
                 bak = games + L"-sporecoop-backup";
    CreateDirectoryW(games.c_str(), nullptr);
    CreateDirectoryW(tmp.c_str(), nullptr);
    std::string err;
    put(tmp + L"\\Game3-20260101-101010-123\\stars.db", "old temp");
    set_age(tmp + L"\\Game3-20260101-101010-123", 3600);
    Sleep(3000); // (Wine may not keep a creation time set by hand: the age rule is 2 s here)
    put(tmp + L"\\Game3-20260101-101011-124\\stars.db", "fresh temp");
    put(tmp + L"\\Game4-old-20260101-101010-125\\Terra.spo", "the only copy of Game4");
    put(games + L"\\Game6\\Vulcan.spo", "Game6 now");
    put(tmp + L"\\Game6-old-20260101-101010-126\\Vulcan.spo", "an older Game6");
    put(tmp + L"\\notes\\x.txt", "not ours");
    slotfs::g_test_cleanup_age_s = 2;
    CHECK(wr(games + L"\\Game0", world("Terra", "T"), "Alice", "Terra", 1, err));
    slotfs::g_test_cleanup_age_s = 600;
    CHECK(!exists(tmp + L"\\Game3-20260101-101010-123"));    // an old temp copy: deleted
    CHECK(exists(tmp + L"\\Game3-20260101-101011-124"));     // a fresh one (maybe another write): kept
    CHECK(get(games + L"\\Game4\\Terra.spo") == "the only copy of Game4"); // back into its slot
    CHECK(get(games + L"\\Game6\\Vulcan.spo") == "Game6 now");
    CHECK(get(bak + L"\\Game6-old-20260101-101010-126\\Vulcan.spo") == "an older Game6"); // kept aside
    CHECK(exists(tmp + L"\\notes\\x.txt"));
    // another instance holds the write lock: nothing is touched
    HANDLE mx = CreateMutexW(nullptr, TRUE, L"Local\\SporeCoopSlotWrite");
    if (slotfs::g_cleanup_fix) {
        // the mutex is owned by this thread here, so take it from another thread
        HANDLE th = CreateThread(nullptr, 0, busy_writer, &games, 0, nullptr);
        WaitForSingleObject(th, 30000);
        DWORD code = 99;
        GetExitCodeThread(th, &code);
        CloseHandle(th);
        CHECK(code == (DWORD)slotfs::WriteFail::Busy);
        CHECK(!exists(games + L"\\Game1"));
    }
    ReleaseMutex(mx);
    CloseHandle(mx);
}

// BUG-0142: a name outside the ANSI codepage survives a write and a read through the profile API;
// a coop.ini edited by hand in UTF-8 (with or without a BOM) is read as UTF-8
static void test_ini_unicode()
{
    std::wstring f = g_tmp + L"\\coop.ini";
    const char* name = "\xD0\x92\xD0\xB0\xD1\x81\xD1\x8F \xE5\xA4\xAA\xE9\x83\x8E"; // "Вася 太郎"
    put(f, "; SporeCoop settings\r\n[coop]\r\nname=Player\r\nshare_world=1\r\n");
    CHECK(skini::write_str(f, "coop", "name", name));
    CHECK(skini::read_str(f, "coop", "name", "") == name);
    CHECK(skini::read_int(f, "coop", "share_world", 0) == 1); // the rest of the file is kept
    std::wstring g = g_tmp + L"\\hand.ini";
    put(g, "[coop]\r\nname=J\xC3\xB6rg\r\n"); // UTF-8 without a BOM (Notepad, any Linux editor)
    CHECK(skini::read_str(g, "coop", "name", "") == "J\xC3\xB6rg");
    std::wstring h = g_tmp + L"\\bom.ini";
    put(h, "\xEF\xBB\xBF[coop]\r\nname=\xD0\x92\xD0\xB0\xD1\x81\xD1\x8F\r\n"); // UTF-8 with a BOM
    CHECK(skini::read_str(h, "coop", "name", "") == "\xD0\x92\xD0\xB0\xD1\x81\xD1\x8F");
    std::wstring a = g_tmp + L"\\ascii.ini";
    put(a, "[sporekit]\r\nlog_level=1\r\n");
    CHECK(skini::read_str(a, "sporekit", "log_level", "") == "1");
    CHECK(get(a) == "[sporekit]\r\nlog_level=1\r\n"); // ASCII files stay ASCII (tools edit them with sed)
    std::wstring m = g_tmp + L"\\missing.ini"; // a new file gets a non-ASCII value
    CHECK(skini::write_str(m, "coop", "name", name));
    CHECK(skini::read_str(m, "coop", "name", "") == name);

    // Settings in a report must fit the remaining budget in full, including any encoding marker.
    std::string raw;
    const std::string source = get(f);
    CHECK(!source.empty() && !skini::read_all(f, raw, source.size() - 1) && raw.empty());
    CHECK(skini::read_all(f, raw, source.size()) && raw == source);

    // BUG-0244: the coop.ini every upgrading player has, written by 0.7.2.x through the profile API in
    // the ANSI codepage ("J\xF6rg" in cp1252): read as CP_ACP (it is not UTF-8) and converted once
    UINT acp = GetACP();
    printf("  ANSI codepage %u\n", acp);
    if (acp == CP_UTF8) {
        printf("  NOT RUN: the ANSI codepage is UTF-8 (the ANSI case equals the UTF-8 case)\n");
        return;
    }
    const wchar_t* cands[] = {L"J\u00f6rg", L"\u0412\u0430\u0441\u044f", L"\u03a3\u03bf\u03c6\u03af\u03b1", L"\u592a\u90ce"};
    std::string ansi;
    std::wstring wname;
    for (const wchar_t* c : cands) {
        BOOL used = FALSE;
        char buf[64];
        int n = WideCharToMultiByte(CP_ACP, WC_NO_BEST_FIT_CHARS, c, -1, buf, sizeof buf, nullptr, &used);
        if (n > 1 && !used) {
            ansi.assign(buf, n - 1);
            wname = c;
            break;
        }
    }
    CHECK(!ansi.empty());
    if (ansi.empty())
        return;
    std::wstring o = g_tmp + L"\\ansi.ini";
    put(o, "[coop]\r\nname=" + ansi + "\r\nshare_world=1\r\n");
    char u8[64];
    int un = WideCharToMultiByte(CP_UTF8, 0, wname.c_str(), -1, u8, sizeof u8, nullptr, nullptr);
    CHECK(skini::read_str(o, "coop", "name", "") == std::string(u8, un - 1));
    CHECK(skini::read_int(o, "coop", "share_world", 0) == 1);
    std::string disk = get(o); // converted once: UTF-16 LE with a BOM (the caches have no reset: read the bytes)
    std::wstring want = L"name=" + wname;
    CHECK(disk.size() >= 2 && (unsigned char)disk[0] == 0xFF && (unsigned char)disk[1] == 0xFE &&
          disk.find(std::string((const char*)want.data(), want.size() * sizeof(wchar_t))) != std::string::npos);
}

// BUG-0245: a UTF-16 BE file was decoded as the ANSI codepage and saved over the original; a UTF-16
// file without a BOM was converted on a guess; a second instance holding the temp name (or the lock)
// made a non-ASCII write land as "????"
static std::string utf16(const std::wstring& w, bool be)
{
    std::string o;
    for (wchar_t c : w) {
        unsigned char hi = (unsigned char)(c >> 8), lo = (unsigned char)c;
        o += (char)(be ? hi : lo);
        o += (char)(be ? lo : hi);
    }
    return o;
}

struct HoldLock {
    const wchar_t* name;
    HANDLE taken;
};
static DWORD WINAPI hold_lock(void* a)
{
    auto* h = (HoldLock*)a;
    HANDLE m = CreateMutexW(nullptr, TRUE, h->name);
    SetEvent(h->taken);
    Sleep(1000);
    ReleaseMutex(m);
    CloseHandle(m);
    return 0;
}

static void test_ini_encoding()
{
    const char* vasya = "\xD0\x92\xD0\xB0\xD1\x81\xD1\x8F"; // "Вася"
    const std::wstring text = L"[coop]\r\nname=\x0412\x0430\x0441\x044F\r\nshare_world=1\r\n";
    // 1. UTF-16 BE with a BOM: converted losslessly
    std::wstring be = g_tmp + L"\\be.ini";
    put(be, "\xFE\xFF" + utf16(text, true));
    std::string got = skini::read_str(be, "coop", "name", "");
    printf("  UTF-16 BE: name='%s' share_world=%d first bytes %02X %02X\n", got.c_str(),
           skini::read_int(be, "coop", "share_world", 0), (unsigned char)get(be)[0], (unsigned char)get(be)[1]);
    CHECK(got == vasya);
    CHECK(skini::read_int(be, "coop", "share_world", 0) == 1);
    CHECK(get(be).rfind("\xFF\xFE", 0) == 0);
    // 2. UTF-16 LE without a BOM: left as it is, a non-ASCII write refused
    std::wstring nb = g_tmp + L"\\nobom.ini";
    std::string raw = utf16(L"[coop]\r\nname=Player\r\n", false);
    put(nb, raw);
    skini::read_str(nb, "coop", "name", "");
    bool w = skini::write_str(nb, "coop", "name", vasya);
    printf("  UTF-16 without BOM: write=%d unchanged=%d\n", w, get(nb) == raw);
    CHECK(!w && get(nb) == raw);
    // 3. another instance holds the temp name: never "????", the next write after it stores the name
    std::wstring a = g_tmp + L"\\held.ini";
    put(a, "[coop]\r\nname=Player\r\n");
    HANDLE t = CreateFileW((a + L".sporecoop-tmp").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    bool w1 = skini::write_str(a, "coop", "name", vasya);
    std::string held = skini::read_str(a, "coop", "name", "");
    CloseHandle(t);
    DeleteFileW((a + L".sporecoop-tmp").c_str());
    bool w2 = skini::write_str(a, "coop", "name", vasya);
    std::string after = skini::read_str(a, "coop", "name", "");
    printf("  temp held: write=%d name='%s'; released: write=%d name='%s'\n", w1, held.c_str(), w2, after.c_str());
    CHECK(held.find('?') == std::string::npos && !w1);
    CHECK(w2 && after == vasya);
    // 4. another instance holds the file's lock for 1 s: the write is refused, nothing is lost
    std::wstring b = g_tmp + L"\\locked.ini";
    put(b, "[coop]\r\nname=Player\r\n");
    wchar_t name[128];
    CHECK(sc_lock_name(L"SporeKitIni-", b.c_str(), name, 128));
    // held by another thread (a mutex is re-entrant for its owner thread)
    HoldLock hold{name, CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE ht = CreateThread(nullptr, 0, hold_lock, &hold, 0, nullptr);
    WaitForSingleObject(hold.taken, 5000);
    bool w3 = skini::write_str(b, "coop", "name", vasya);
    std::string lk = skini::read_str(b, "coop", "name", "");
    WaitForSingleObject(ht, 5000);
    CloseHandle(ht);
    CloseHandle(hold.taken);
    printf("  lock held: write=%d name='%s'\n", w3, lk.c_str());
    if (skini::g_lock_fix)
        CHECK(!w3 && lk == "Player");
    // the same lock name for another spelling of the path
    wchar_t name2[128];
    std::wstring upper = b;
    for (auto& c : upper)
        c = (wchar_t)towupper(c);
    CHECK(sc_lock_name(L"SporeKitIni-", upper.c_str(), name2, 128) && !wcscmp(name, name2));
}

// ---------------- the setup and install.bat ----------------

static std::vector<uint8_t> bytes(const std::string& s) { return std::vector<uint8_t>(s.begin(), s.end()); }

// a pack of version v as tools/mkpack.py builds it (the files a release installs)
static upd::Pack make_pack(const std::string& v)
{
    upd::Pack p;
    p.version = v;
    p.files.push_back({"SporebinEP1/steam_api.dll", 0, bytes("sporekit-loader " + v)});
    p.files.push_back({"SporebinEP1/sporekit.dll", 0, bytes("sporekit " + v)});
    p.files.push_back({"SporebinEP1/mods/coop.dll", 0, bytes("coop " + v)});
    p.files.push_back({"SporebinEP1/mods/sporekit/symbols/gog2024_dc04aee5.sym", 0, bytes("sym " + v)});
    p.files.push_back({"Data/SporeCoop.package", 0, bytes("package " + v)});
    p.files.push_back({"SporebinEP1/mods/coop.ini", upd::kOnlyIfMissing, bytes("[coop]\r\nname=Player\r\n")});
    p.files.push_back({"SporebinEP1/mods/sporecoop.version", 0, bytes(v + "\n")});
    return p;
}

static std::string get_all(const std::wstring& p)
{
    HANDLE f = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return {};
    std::string b(1 << 20, '\0');
    DWORD got = 0;
    ReadFile(f, b.data(), (DWORD)b.size(), &got, nullptr);
    CloseHandle(f);
    b.resize(got);
    return b;
}

static void put_bytes(const std::wstring& p, const std::vector<uint8_t>& b) { put(p, std::string(b.begin(), b.end())); }

static std::wstring fake_game(const wchar_t* name)
{
    std::wstring g = fresh_dir(name);
    put(g + L"\\SporebinEP1\\SporeApp.exe", "not the game");
    put(g + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
    CreateDirectoryW((g + L"\\Data").c_str(), nullptr);
    return g;
}

// every file of version v in place (the setup's result is one version, never a mix)
static bool all_of_version(const std::wstring& g, const std::string& v, bool quiet = false)
{
    bool ok = get(g + L"\\SporebinEP1\\steam_api.dll") == "sporekit-loader " + v &&
              get(g + L"\\SporebinEP1\\sporekit.dll") == "sporekit " + v &&
              get(g + L"\\SporebinEP1\\mods\\coop.dll") == "coop " + v &&
              get(g + L"\\Data\\SporeCoop.package") == "package " + v && upd::installed_version(g) == v;
    if (!ok && !quiet)
        printf("  state: steam_api=%s sporekit=%s coop=%s version=%s\n",
               get(g + L"\\SporebinEP1\\steam_api.dll").c_str(), get(g + L"\\SporebinEP1\\sporekit.dll").c_str(),
               get(g + L"\\SporebinEP1\\mods\\coop.dll").c_str(), upd::installed_version(g).c_str());
    return ok;
}

// BUG-0094: offline the setup took the first SporeCoop-*.pack listed and installed it over a newer
// version without asking
static void test_setup_packs()
{
    printf("setup: the newest local pack, no silent downgrade (BUG-0094)\n");
    std::wstring g = fake_game(L"setup_packs");
    std::wstring dir = fresh_dir(L"setup_packs_dl");
    for (const char* v : {"0.10.0", "0.11.0", "0.9.0"})
        put_bytes(dir + L"\\SporeCoop-" + upd::widen(v) + L".pack", upd::write_pack(make_pack(v)));
    inst::Options o;
    o.pack_dir = dir;
    o.api = "http://127.0.0.1:9/"; // offline
    std::wstring lp = inst::local_pack(o);
    printf("  local pack: %s\n", upd::narrow(lp).c_str());
    CHECK(lp == dir + L"\\SporeCoop-0.11.0.pack" || g_old); // the listing order under Wine is the host's
    upd::ReleaseBox box;
    std::string msg;
    o.pack = dir + L"\\SporeCoop-0.11.0.pack";
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok);
    CHECK(all_of_version(g, "0.11.0"));
    put(g + L"\\SporebinEP1\\mods\\coop.ini", "[coop]\r\nname=Alice\r\n");
    // an older setup next to an old pack, offline: "Reinstall"
    o.pack = dir + L"\\SporeCoop-0.9.0.pack";
    std::string older, have;
    inst::Result r = inst::do_install(g, o, box, msg, {}, &older, &have);
    printf("  older pack: %s\n", msg.c_str());
    CHECK(r == inst::Result::Older);
    CHECK(older == "0.9.0" && have == "0.11.0");
    CHECK(all_of_version(g, "0.11.0"));
    // the player said yes (or /downgrade)
    o.downgrade = true;
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok);
    CHECK(all_of_version(g, "0.9.0"));
    CHECK(get(g + L"\\SporebinEP1\\mods\\coop.ini") == "[coop]\r\nname=Alice\r\n");
}

struct FindWnd {
    DWORD pid;
    HWND w;
};

static BOOL CALLBACK find_wnd(HWND w, LPARAM lp)
{
    auto* f = (FindWnd*)lp;
    DWORD p = 0;
    wchar_t cls[64] = {};
    GetWindowThreadProcessId(w, &p);
    GetClassNameW(w, cls, 64);
    if (p == f->pid && !wcscmp(cls, L"SporeCoopSetup")) {
        f->w = w;
        return FALSE;
    }
    return TRUE;
}

static HWND setup_window(DWORD pid)
{
    FindWnd f{pid, nullptr};
    EnumWindows(find_wnd, (LPARAM)&f);
    return f.w;
}

static std::wstring exe_dir()
{
    wchar_t self[MAX_PATH];
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    std::wstring s = self;
    return s.substr(0, s.find_last_of(L"\\/"));
}

// BUG-0139: the window could be closed while the job swapped files: ExitProcess killed the job
// between a file's two moves (here: with a test delay of 1.5 s between them)
static void test_setup_close()
{
    printf("setup: closing the window during an install (BUG-0139)\n");
    std::wstring setup = exe_dir() + L"\\SporeCoopSetup.exe";
    if (!exists(setup)) {
        printf("  FAIL no %s\n", upd::narrow(setup).c_str());
        g_fail++;
        return;
    }
    std::wstring g = fake_game(L"setup_close");
    std::wstring dir = fresh_dir(L"setup_close_dl");
    put_bytes(dir + L"\\old.pack", upd::write_pack(make_pack("0.9.0")));
    put_bytes(dir + L"\\new.pack", upd::write_pack(make_pack("0.11.0")));
    {
        inst::Options o;
        o.pack = dir + L"\\old.pack";
        o.pack_dir = dir;
        upd::ReleaseBox box;
        std::string msg;
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok); // 0.9.0 installed
    }
    std::wstring cmd = L"\"" + setup + L"\" \"/dir:" + g + L"\" \"/pack:" + dir + L"\\new.pack\" /api:http://127.0.0.1:9/" +
                       (g_old ? L" /oldfix" : L"");
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", L"1500");
    // BUG-0853: the job's WM_DONE 2 s after the last file: the old wait (all files new, then one
    // WM_CLOSE) always closed into the busy window, which refused it, and the setup never ended
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DONE_DELAY", L"2000");
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi{};
    BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", nullptr);
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DONE_DELAY", nullptr);
    CHECK(started);
    if (!started)
        return;
    HWND w = nullptr;
    for (int i = 0; i < 100 && !w; i++) {
        Sleep(100);
        w = setup_window(pi.dwProcessId);
    }
    CHECK(w != nullptr);
    HWND btn = w ? GetDlgItem(w, 11) : nullptr; // ID_INSTALL
    for (int i = 0; i < 50 && btn && !IsWindowEnabled(btn); i++)
        Sleep(100);
    if (w) {
        PostMessageW(w, WM_COMMAND, MAKEWPARAM(11, BN_CLICKED), (LPARAM)btn);
        Sleep(800);                       // the new files are written, the first swap waits
        PostMessageW(w, WM_CLOSE, 0, 0);  // the window's X (Alt+F4)
        PostMessageW(w, WM_COMMAND, MAKEWPARAM(13, BN_CLICKED), (LPARAM)GetDlgItem(w, 13)); // Close
    }
    bool closed_early = WaitForSingleObject(pi.hProcess, 2000) == WAIT_OBJECT_0;
    printf("  closed during the job: %s\n", closed_early ? "yes" : "no (refused)");
    CHECK(!closed_early);
    if (g_close_wait_fix) {
        // BUG-0853: the job is over when the window enables Close again (refresh() after WM_DONE)
        HWND close = w ? GetDlgItem(w, 13) : nullptr; // ID_CLOSE
        int waited = 0;
        for (; waited < 300 && !closed_early && close && !IsWindowEnabled(close); waited++)
            Sleep(100);
        printf("  Close enabled again after %.1f s\n", waited / 10.0);
    } else // the old wait: the files only (the window may still be busy)
        for (int i = 0; i < 200 && !closed_early && !all_of_version(g, "0.11.0", true); i++)
            Sleep(100);
    if (!closed_early && w)
        PostMessageW(w, WM_CLOSE, 0, 0);
    bool ended = WaitForSingleObject(pi.hProcess, 20000) == WAIT_OBJECT_0;
    if (!ended)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    CHECK(ended);
    CHECK(exists(g + L"\\SporebinEP1\\steam_api.dll"));
    CHECK(all_of_version(g, "0.11.0"));
}

static bool run_bat(const std::wstring& bin, const wchar_t* name = L"install.bat")
{
    std::wstring cmd = std::wstring(L"cmd.exe /c ") + name + L" < NUL > NUL";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, bin.c_str(), &si, &pi))
        return false;
    bool ok = WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0;
    if (!ok)
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return ok;
}

// BUG-0080: install.bat run again over an installed SporeCoop (the documented manual update)
// replaced mods\coop.ini: the player's name and the [update] check=0 opt-out were lost
static void test_install_bat()
{
    printf("install.bat keeps the player's .ini files (BUG-0080)\n");
    if (g_bat.empty()) {
        printf("  (skipped: no --bat)\n");
        return;
    }
    std::wstring g = fake_game(L"bat");
    std::wstring bin = g + L"\\SporebinEP1", sc = bin + L"\\SporeCoop";
    CHECK(CopyFileW(g_bat.c_str(), (bin + L"\\install.bat").c_str(), FALSE));
    put(sc + L"\\steam_api.sporekit.dll", "sporekit-loader 1");
    put(sc + L"\\sporekit.dll", "sporekit 1");
    put(sc + L"\\SporeCoop.package", "package 1");
    put(sc + L"\\mods\\coop.dll", "coop 1");
    put(sc + L"\\mods\\coop.ini", "[coop]\r\nname=Player\r\n");
    put(sc + L"\\mods\\sporekit.ini", "[kit]\r\nconsole=1\r\n");
    put(sc + L"\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym", "sym 1");
    if (!g_excl.empty()) // tools/package.sh puts it there
        CHECK(CopyFileW(g_excl.c_str(), (sc + L"\\ini.exclude").c_str(), FALSE));
    CHECK(run_bat(bin));
    CHECK(get(bin + L"\\mods\\coop.dll") == "coop 1");
    CHECK(get(bin + L"\\mods\\coop.ini") == "[coop]\r\nname=Player\r\n"); // a fresh install gets the defaults
    CHECK(get(bin + L"\\mods\\sporekit.ini") == "[kit]\r\nconsole=1\r\n");
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym") == "sym 1");
    CHECK(get(bin + L"\\steam_api.dll") == "sporekit-loader 1");
    CHECK(get(bin + L"\\steam_api_orig.dll") == "the game's steam api");
    CHECK(get(g + L"\\Data\\SporeCoop.package") == "package 1");
    // the player plays: a name, no update check; then the next zip over it
    const std::string mine = "[coop]\r\nname=Alice\r\n[update]\r\ncheck=0\r\n";
    put(bin + L"\\mods\\coop.ini", mine);
    DeleteFileW((bin + L"\\mods\\sporekit.ini").c_str());
    put(sc + L"\\mods\\coop.dll", "coop 2");
    put(sc + L"\\sporekit.dll", "sporekit 2");
    put(sc + L"\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym", "sym 2");
    CHECK(run_bat(bin));
    printf("  coop.ini after the reinstall: %s\n", get(bin + L"\\mods\\coop.ini") == mine ? "kept" : "replaced");
    CHECK(get(bin + L"\\mods\\coop.ini") == mine);
    CHECK(get(bin + L"\\mods\\sporekit.ini") == "[kit]\r\nconsole=1\r\n"); // a missing one comes back
    CHECK(get(bin + L"\\mods\\coop.dll") == "coop 2");
    CHECK(get(bin + L"\\sporekit.dll") == "sporekit 2");
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\gog2024_dc04aee5.sym") == "sym 2");
}

// install.bat's exit code (-1: it did not run or end)
static int run_bat_code(const std::wstring& bin, const wchar_t* name = L"install.bat")
{
    std::wstring cmd = std::wstring(L"cmd.exe /c ") + name + L" < NUL > NUL";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, bin.c_str(), &si, &pi))
        return -1;
    DWORD code = (DWORD)-1;
    if (WaitForSingleObject(pi.hProcess, 60000) == WAIT_OBJECT_0)
        GetExitCodeProcess(pi.hProcess, &code);
    else
        TerminateProcess(pi.hProcess, 1);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}

// the zip's SporeCoop folder next to a fake game (as tools/package.sh stages it)
static void stage_zip(const std::wstring& bin, const char* v)
{
    std::wstring sc = bin + L"\\SporeCoop";
    CHECK(CopyFileW(g_bat.c_str(), (bin + L"\\install.bat").c_str(), FALSE));
    put(sc + L"\\steam_api.sporekit.dll", std::string("\r\nsporekit-loader (SporeCoop)\r\n ") + v);
    put(sc + L"\\sporekit.dll", std::string("sporekit ") + v);
    put(sc + L"\\SporeCoop.package", std::string("package ") + v);
    put(sc + L"\\mods\\coop.dll", std::string("coop ") + v);
    put(sc + L"\\mods\\coop.ini", "[coop]\r\nname=Player\r\n");
    if (!g_excl.empty())
        CHECK(CopyFileW(g_excl.c_str(), (sc + L"\\ini.exclude").c_str(), FALSE));
}

// BUG-1425 (KIT-25 of the 0.7.15.5 audit): install.bat copied steam_api.dll to steam_api_orig.dll whenever that
// backup was missing, also when steam_api.dll was SporeCoop's loader already (a reinstall after the backup was lost to
// an antivirus or a cleanup): the loader then loaded itself and the game did not start. And every copy's result was
// hidden: "SporeCoop installed." (exit 0) after a copy that failed (a read-only or locked file, Program Files).
static void test_install_bat_backup()
{
    printf("install.bat keeps the game's steam_api.dll, a failed copy is said (BUG-1425)\n");
    if (g_bat.empty()) {
        printf("  (skipped: no --bat)\n");
        return;
    }
    // 1. installed, then the backup lost: steam_api.dll is the loader; nothing may be copied over the backup's place
    std::wstring g = fake_game(L"kit25a"), bin = g + L"\\SporebinEP1";
    stage_zip(bin, "1");
    CHECK(run_bat_code(bin) == 0);
    CHECK(get(bin + L"\\steam_api_orig.dll") == "the game's steam api");
    DeleteFileW((bin + L"\\steam_api_orig.dll").c_str());
    int code = run_bat_code(bin);
    std::string orig = exists(bin + L"\\steam_api_orig.dll") ? get(bin + L"\\steam_api_orig.dll") : "(none)";
    printf("  1. backup lost, reinstall: exit %d, steam_api_orig.dll '%s'\n", code, orig.substr(0, 40).c_str());
    CHECK(code == 1);
    CHECK(orig.find("sporekit-loader") == std::string::npos);
    // 2. a backup that is the loader (left by such a reinstall) and the game's file back in steam_api.dll (Steam's
    //    file check): the game's file becomes the backup, the loader goes in
    g = fake_game(L"kit25b"), bin = g + L"\\SporebinEP1";
    stage_zip(bin, "2");
    put(bin + L"\\steam_api_orig.dll", "\r\nsporekit-loader (SporeCoop)\r\n 1");
    code = run_bat_code(bin);
    orig = get(bin + L"\\steam_api_orig.dll");
    printf("  2. a loader as the backup, the game's file back: exit %d, steam_api_orig.dll '%s'\n", code,
           orig.substr(0, 40).c_str());
    CHECK(code == 0);
    CHECK(orig == "the game's steam api");
    CHECK(get(bin + L"\\steam_api.dll").find("sporekit-loader") != std::string::npos);
    // 3. a copy fails (sporekit.dll held open exclusively, as when Spore is running): no "installed", exit 1
    g = fake_game(L"kit25c"), bin = g + L"\\SporebinEP1";
    stage_zip(bin, "3");
    put(bin + L"\\sporekit.dll", "locked sporekit");
    HANDLE hold = CreateFileW((bin + L"\\sporekit.dll").c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, 0, nullptr);
    CHECK(hold != INVALID_HANDLE_VALUE);
    code = run_bat_code(bin);
    if (hold != INVALID_HANDLE_VALUE)
        CloseHandle(hold);
    printf("  3. sporekit.dll locked: exit %d, sporekit.dll '%s'\n", code,
           get(bin + L"\\sporekit.dll").substr(0, 30).c_str());
    CHECK(code == 1);
    // 4. INF-10: read-only installed files + read-only pending/staging (.new including sporekit.ini.new) succeed
    g = fake_game(L"inf10_ro"), bin = g + L"\\SporebinEP1";
    stage_zip(bin, "4");
    put(bin + L"\\sporekit.dll", "ro sporekit");
    put(bin + L"\\mods\\coop.dll", "ro coop");
    put(g + L"\\Data\\SporeCoop.package", "ro package");
    put(bin + L"\\mods\\sporecoop.pending", "SporebinEP1/mods/coop.dll\n");
    put(bin + L"\\mods\\sporekit.ini.new", "stale kit ini");
    put(bin + L"\\steam_api.dll.new", "stale loader");
    for (const std::wstring& p : {bin + L"\\steam_api.dll", bin + L"\\sporekit.dll", bin + L"\\mods\\coop.dll",
                                  g + L"\\Data\\SporeCoop.package", bin + L"\\mods\\sporecoop.pending",
                                  bin + L"\\mods\\sporekit.ini.new", bin + L"\\steam_api.dll.new"})
        SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_READONLY);
    code = run_bat_code(bin);
    printf("  4. read-only files + stale .new (INF-10): exit %d\n", code);
    CHECK(code == 0);
    CHECK(get(bin + L"\\sporekit.dll") == "sporekit 4");
    CHECK(get(bin + L"\\mods\\coop.dll") == "coop 4");
    CHECK(get(g + L"\\Data\\SporeCoop.package") == "package 4");
    CHECK(!exists(bin + L"\\mods\\sporecoop.pending"));
    CHECK(!exists(bin + L"\\mods\\sporekit.ini.new"));
    CHECK(!exists(bin + L"\\steam_api.dll.new"));
}

// ---------------- BUG-0391: a Spore folder without Galactic Adventures ----------------

// Steam's base Spore: SporeBin, Data, Support, ... and no SporebinEP1 (the Galactic Adventures DLC)
static std::wstring spore_no_ga(const wchar_t* name)
{
    std::wstring g = fresh_dir(name);
    put(g + L"\\SporeBin\\SporeApp.exe", "base spore");
    put(g + L"\\Data\\Spore_Game.package", "data");
    put(g + L"\\Support\\readme.txt", "support");
    put(g + L"\\steam_appid.txt", "17390");
    return g;
}

static void test_ga_folder()
{
    printf("setup: a Spore folder without Galactic Adventures (BUG-0391)\n");
    std::wstring lib = fresh_dir(L"ga_lib");
    std::wstring spore = lib + L"\\steamapps\\common\\Spore";
    CreateDirectoryW((lib + L"\\steamapps").c_str(), nullptr);
    CreateDirectoryW((lib + L"\\steamapps\\common").c_str(), nullptr);
    put(spore + L"\\SporeBin\\SporeApp.exe", "base spore");
    put(spore + L"\\steam_appid.txt", "17390");
    CreateDirectoryW((spore + L"\\Data").c_str(), nullptr);
    CHECK(!inst::is_game(spore));
    // the player picked SporeBin (the report) or typed the folder with a slash
    std::wstring r = inst::game_root_of(spore + L"\\SporeBin");
    printf("  SporeBin -> %s\n", upd::narrow(r).c_str());
    CHECK(r == spore);
    CHECK(inst::game_root_of(spore + L"\\SporeBin\\") == spore);
    CHECK(inst::game_root_of(spore) == spore);
    std::string why = inst::folder_problem(spore);
    printf("  says: %s\n", why.c_str());
    CHECK(why.find("Galactic Adventures is not installed") != std::string::npos);
    CHECK(why.find("Spore Galactic Adventures DLC") != std::string::npos);
    // the install job says the same (silent mode: its log)
    upd::ReleaseBox box;
    inst::Options o;
    o.api = "http://127.0.0.1:9/";
    std::string msg;
    CHECK(inst::do_install(spore, o, box, msg) == inst::Result::Failed);
    CHECK(msg.find("Galactic Adventures is not installed") != std::string::npos);
    // a folder that is no Spore at all keeps the plain advice
    std::wstring other = fresh_dir(L"ga_other");
    CHECK(inst::folder_problem(other).find("Galactic Adventures") == std::string::npos);
    CHECK(inst::game_root_of(other) == other);
    // a real game folder: SporebinEP1 picked -> the game folder (the old rule stays)
    std::wstring g = fake_game(L"ga_game");
    CHECK(inst::game_root_of(g + L"\\SporebinEP1") == g);
    CHECK(inst::folder_problem(g).empty());
    // the auto-detection: Steam's libraryfolders.vdf (new and old format) leads to the library
    std::string lib_esc; // the vdf escapes backslashes
    for (char c : upd::narrow(lib))
        lib_esc += c == '\\' ? std::string("\\\\") : std::string(1, c);
    std::string vdf = "\"libraryfolders\"\n{\n\t\"0\"\n\t{\n\t\t\"path\"\t\t\"C:\\\\Program Files (x86)\\\\Steam\"\n"
                      "\t\t\"apps\"\n\t\t{\n\t\t\t\"17390\"\t\t\"1234\"\n\t\t}\n\t}\n\t\"1\"\n\t{\n\t\t\"path\"\t\t\"" +
                      lib_esc + "\"\n\t}\n}\n";
    auto libs = inst::steam_libraries(vdf);
    CHECK(libs.size() == 2 && libs[0] == L"C:\\Program Files (x86)\\Steam" && libs.size() > 1 && libs[1] == lib);
    auto old_libs = inst::steam_libraries("\"LibraryFolders\"\n{\n\t\"TimeNextStatsReport\"\t\t\"1\"\n\t\"1\"\t\t\"D:\\\\Games\\\\Steam\"\n}\n");
    CHECK(old_libs.size() == 1 && old_libs[0] == L"D:\\Games\\Steam");
    // no game anywhere, one Spore without GA: the setup shows that folder (and says why)
    std::vector<std::wstring> cand = {L"", other, libs.size() > 1 ? libs[1] + L"\\steamapps\\common\\Spore" : L""};
    std::wstring picked = inst::pick_game(cand);
    printf("  detected: %s\n", upd::narrow(picked).c_str());
    CHECK(picked == spore);
    cand.push_back(g); // a real game wins over it
    CHECK(inst::pick_game(cand) == g);
}

// child windows' texts of the setup window, joined by '\n'
static BOOL CALLBACK child_text(HWND c, LPARAM lp)
{
    wchar_t b[1024] = {};
    DWORD_PTR n = 0;
    SendMessageTimeoutW(c, WM_GETTEXT, 1024, (LPARAM)b, SMTO_ABORTIFHUNG, 2000, &n);
    *(std::wstring*)lp += std::wstring(b) + L"\n";
    return TRUE;
}

static std::wstring setup_exe() { return g_setup.empty() ? exe_dir() + L"\\SporeCoopSetup.exe" : g_setup; }

// starts the setup window hidden with these arguments; returns its window (or nullptr)
static HWND start_setup(const std::wstring& args, PROCESS_INFORMATION& pi)
{
    std::wstring cmd = L"\"" + setup_exe() + L"\" " + args;
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", L"1"); // no "Spore is running" question
    STARTUPINFOW si{sizeof si};
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    pi = {};
    BOOL started = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", nullptr);
    if (!started)
        return nullptr;
    HWND w = nullptr;
    for (int i = 0; i < 100 && !w; i++) {
        Sleep(100);
        w = setup_window(pi.dwProcessId);
    }
    return w;
}

static void stop_setup(HWND w, PROCESS_INFORMATION& pi)
{
    if (w)
        PostMessageW(w, WM_CLOSE, 0, 0);
    if (pi.hProcess && WaitForSingleObject(pi.hProcess, 10000) != WAIT_OBJECT_0)
        TerminateProcess(pi.hProcess, 1);
    if (pi.hProcess)
        CloseHandle(pi.hProcess);
    if (pi.hThread)
        CloseHandle(pi.hThread);
}

// what the player saw: the setup window with SporeBin chosen in a Spore folder without SporebinEP1
static void test_setup_ga_window()
{
    printf("setup window: SporeBin of a Spore without Galactic Adventures (BUG-0391)\n");
    if (!exists(setup_exe())) {
        printf("  FAIL no %s\n", upd::narrow(setup_exe()).c_str());
        g_fail++;
        return;
    }
    std::wstring spore = spore_no_ga(L"ga_window");
    PROCESS_INFORMATION pi;
    HWND w = start_setup(L"\"/dir:" + spore + L"\\SporeBin\" /api:http://127.0.0.1:9/" + (inst::g_ga_fix ? L"" : L" /oldga"), pi);
    CHECK(w != nullptr);
    std::wstring texts;
    if (w) {
        Sleep(500);
        EnumChildWindows(w, child_text, (LPARAM)&texts);
    }
    std::string t = upd::narrow(texts);
    printf("  window: %s\n", t.substr(0, t.find("Installed:")).c_str());
    CHECK(t.find("Game: Galactic Adventures is not installed") != std::string::npos);
    CHECK(t.find(upd::narrow(spore) + "\n") != std::string::npos); // the folder field stepped up from SporeBin
    HWND btn = w ? GetDlgItem(w, 11) : nullptr; // ID_INSTALL
    CHECK(btn && !IsWindowEnabled(btn));
    stop_setup(w, pi);
}

// ---------------- BUG-0391, Steam: Galactic Adventures is app 24720 in "Spore 24720" ----------------

static void put_acf(const std::wstring& steamapps, const char* installdir)
{
    put(steamapps + L"\\appmanifest_24720.acf", std::string("\"AppState\"\n{\n\t\"appid\"\t\t\"24720\"\n\t\"name\"\t\t") +
                                                    "\"Spore: Galactic Adventures\"\n\t\"installdir\"\t\t\"" + installdir +
                                                    "\"\n}\n");
}

// a Steam library as Steam lays out Spore + Galactic Adventures: base Spore (17390) in common\Spore
// (SporeBin, no SporebinEP1), GA (24720) in common\<ga_dir> with SporebinEP1. Returns the library
static std::wstring steam_lib(const wchar_t* name, const wchar_t* ga_dir, const char* acf_dir)
{
    std::wstring lib = fresh_dir(name);
    std::wstring common = lib + L"\\steamapps\\common";
    put(common + L"\\Spore\\SporeBin\\SporeApp.exe", "base spore");
    put(common + L"\\Spore\\runme.exe", "runme");
    CreateDirectoryW((common + L"\\Spore\\Data").c_str(), nullptr);
    if (ga_dir) {
        put(common + L"\\" + ga_dir + L"\\SporebinEP1\\SporeApp.exe", "spore ga");
        put(common + L"\\" + ga_dir + L"\\SporebinEP1\\steam_api.dll", "the game's steam api");
        put(common + L"\\" + ga_dir + L"\\SporeBin\\SporeApp.exe", "base spore");
        CreateDirectoryW((common + L"\\" + ga_dir + L"\\Data").c_str(), nullptr);
    }
    if (acf_dir)
        put_acf(lib + L"\\steamapps", acf_dir);
    return lib;
}

static std::wstring lower_w(std::wstring s)
{
    for (auto& c : s)
        c = towlower(c);
    return s;
}

static void test_steam_ga_folder()
{
    printf("setup: Steam's Galactic Adventures folder next to base Spore (BUG-0391)\n");
    std::wstring lib = steam_lib(L"steam_lib", L"spore 24720", "spore 24720"); // as Steam writes it
    std::wstring common = lib + L"\\steamapps\\common", spore = common + L"\\Spore", ga = common + L"\\spore 24720";
    CHECK(inst::spore_without_ga(spore) && inst::is_game(ga));
    CHECK(inst::acf_installdir("\"AppState\"\n{\n\t\"installdir\"\t\t\"spore 24720\"\n}\n") == "spore 24720");
    auto gf = inst::ga_folders(lib);
    CHECK(!gf.empty() && gf[0] == ga);
    // the player's choice: SporeBin of base Spore, or base Spore itself, or steamapps\common
    std::string note;
    std::wstring r = inst::resolve_root(spore + L"\\SporeBin", {}, &note);
    printf("  SporeBin -> %s\n  says: %s\n", upd::narrow(r).c_str(), note.c_str());
    CHECK(lower_w(r) == lower_w(ga));
    CHECK(note.find("Galactic Adventures is installed in") != std::string::npos && note.find("using that folder") != std::string::npos);
    CHECK(lower_w(inst::resolve_root(spore)) == lower_w(ga));
    CHECK(lower_w(inst::resolve_root(common)) == lower_w(ga));
    CHECK(inst::resolve_root(ga, {}, &note) == ga && note.empty()); // a game folder stays
    // no appmanifest: "Spore 24720" by name (any case)
    std::wstring lib2 = steam_lib(L"steam_lib2", L"Spore 24720", nullptr);
    CHECK(lower_w(inst::resolve_root(lib2 + L"\\steamapps\\common\\Spore")) == lower_w(lib2 + L"\\steamapps\\common\\Spore 24720"));
    // another installdir in the appmanifest wins
    std::wstring lib3 = steam_lib(L"steam_lib3", L"Galactic", "Galactic");
    CHECK(inst::resolve_root(lib3 + L"\\steamapps\\common\\Spore") == lib3 + L"\\steamapps\\common\\Galactic");
    // base Spore in one library, GA in another one
    std::wstring lib4 = steam_lib(L"steam_lib4", nullptr, nullptr);
    std::wstring r4 = inst::resolve_root(lib4 + L"\\steamapps\\common\\Spore\\SporeBin", {lib4, lib}, &note);
    CHECK(lower_w(r4) == lower_w(ga));
    // no GA anywhere: "not installed", and where Steam would put it
    std::wstring r5 = inst::resolve_root(lib4 + L"\\steamapps\\common\\Spore", {lib4});
    std::string why = inst::folder_problem(r5);
    printf("  no GA: %s\n", why.c_str());
    CHECK(r5 == lib4 + L"\\steamapps\\common\\Spore");
    CHECK(why.find("Galactic Adventures is not installed") != std::string::npos && why.find("Spore 24720") != std::string::npos);
}

// the real setup: the window with base Spore's SporeBin chosen, and silent mode installing there
static void test_setup_steam_ga()
{
    printf("setup: base Spore chosen, Galactic Adventures in \"Spore 24720\" (BUG-0391)\n");
    if (!exists(setup_exe())) {
        printf("  FAIL no %s\n", upd::narrow(setup_exe()).c_str());
        g_fail++;
        return;
    }
    std::wstring lib = steam_lib(L"steam_setup", L"spore 24720", "spore 24720");
    std::wstring spore = lib + L"\\steamapps\\common\\Spore", ga = lib + L"\\steamapps\\common\\spore 24720";
    PROCESS_INFORMATION pi;
    HWND w = start_setup(L"\"/dir:" + spore + L"\\SporeBin\" /api:http://127.0.0.1:9/" +
                             (inst::g_ga_dir_fix ? L"" : L" /oldgadir") + (inst::g_ga_fix ? L"" : L" /oldga"), pi);
    CHECK(w != nullptr);
    std::wstring texts;
    if (w) {
        Sleep(500);
        EnumChildWindows(w, child_text, (LPARAM)&texts);
    }
    std::string t = upd::narrow(texts);
    size_t g0 = t.find("Browse...\n");
    printf("  window: %s\n", g0 == std::string::npos ? "?" : t.substr(g0 + 10, t.find("Installed:") - g0 - 10).c_str());
    CHECK(t.find("Galactic Adventures is installed in " + upd::narrow(ga) + ": using that folder.") != std::string::npos);
    CHECK(t.find("not installed: SporeCoop needs") == std::string::npos);
    HWND btn = w ? GetDlgItem(w, 11) : nullptr;
    CHECK(btn && IsWindowEnabled(btn));
    stop_setup(w, pi);
    // silent mode, as the player's choice: SporeCoop goes into the GA folder, base Spore stays as it is
    std::wstring dir = fresh_dir(L"steam_setup_dl");
    put_bytes(dir + L"\\SporeCoop-0.14.0.pack", upd::write_pack(make_pack("0.14.0")));
    std::wstring log = dir + L"\\setup.log";
    std::wstring cmd = L"\"" + setup_exe() + L"\" /S \"/dir:" + spore + L"\\SporeBin\" \"/pack:" + dir +
                       L"\\SporeCoop-0.14.0.pack\" /api:http://127.0.0.1:9/ \"/log:" + log + L"\"" +
                       (inst::g_ga_dir_fix ? L"" : L" /oldgadir") + (inst::g_ga_fix ? L"" : L" /oldga");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION p2{};
    DWORD code = 99;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &p2)) {
        if (WaitForSingleObject(p2.hProcess, 60000) != WAIT_OBJECT_0)
            TerminateProcess(p2.hProcess, 1);
        GetExitCodeProcess(p2.hProcess, &code);
        CloseHandle(p2.hProcess);
        CloseHandle(p2.hThread);
    }
    printf("  /S exit %lu, log: %s", code, get(log).c_str());
    CHECK(code == 0);
    CHECK(all_of_version(ga, "0.14.0"));
    CHECK(!exists(spore + L"\\SporebinEP1"));
}

// read only: the parsing against a real Steam folder (win_unit.py passes the user's when present)
static void test_real_steam()
{
    if (g_steam.empty())
        return;
    printf("setup: a real Steam folder, read only (BUG-0391)\n");
    std::string vdf = get_all(g_steam + L"\\steamapps\\libraryfolders.vdf");
    auto libs = inst::steam_libraries(vdf);
    for (auto& l : libs)
        printf("  library: %s\n", upd::narrow(l).c_str());
    CHECK(!libs.empty());
    std::string acf = get_all(g_steam + L"\\steamapps\\appmanifest_24720.acf");
    if (acf.empty()) {
        printf("  no appmanifest_24720.acf (Galactic Adventures not installed there)\n");
        return;
    }
    std::string dir = inst::acf_installdir(acf);
    printf("  GA installdir: '%s'\n", dir.c_str());
    CHECK(!dir.empty());
    auto gf = inst::ga_folders(g_steam);
    CHECK(!gf.empty() && gf[0] == g_steam + L"\\steamapps\\common\\" + upd::widen(dir));
    std::wstring base = g_steam + L"\\steamapps\\common\\Spore";
    if (exists(base + L"\\SporeBin") && inst::is_game(gf[0])) {
        std::string note;
        std::wstring r = inst::resolve_root(base + L"\\SporeBin", {}, &note);
        printf("  base Spore\\SporeBin -> %s (%s)\n", upd::narrow(r).c_str(), note.c_str());
        CHECK(r == gf[0]);
    }
}

// ---------------- BUG-0392: the GitHub API answers 403 / 429 ----------------

// a local stand-in for api.github.com and github.com: the API path refuses, the release page
// redirects to the tag, the assets are under releases/download/<tag>/
struct FakeRel {
    std::string tag, version;
    bool prerelease = false, draft = false;
    std::vector<uint8_t> pack;
    std::string sums;
};

struct FakeGithub {
    int api_status = 403;          // the API's answer (200: a JSON release)
    int web_status = 302;          // the release page: 302 to the tag, else this status
    int atom_status = 0;           // 0 = follow web_status (200 when 302), else explicit HTTP status for releases.atom
    bool relative = false;         // the redirect's Location without the origin
    std::string tag = "v0.12.0";
    std::vector<uint8_t> pack;     // served as SporeCoop-<tag without v>.pack
    std::string sums;              // SHA256SUMS.txt
    std::vector<FakeRel> list;     // BUG-1545: multi-release list (/releases?per_page=30 and releases.atom)
    int api_hits = 0, web_hits = 0, asset_hits = 0, tag_hits = 0, list_hits = 0, atom_hits = 0;
    // BUG-0755: the next fail_left requests of a path ending in fail_path fail: fail_status 0 = the
    // connection is closed without an answer, -1 = the body breaks off halfway, else that status
    // (with Retry-After: retry_after when >= 0)
    std::string fail_path;
    int fail_left = 0, fail_status = 504, retry_after = -1, fail_hits = 0;
};
static FakeGithub g_gh;
static std::mutex g_gh_mu;
static SOCKET g_gh_sock = INVALID_SOCKET;
static int g_gh_port;

static void gh_answer(SOCKET c)
{
    std::string req;
    char b[2048];
    while (req.find("\r\n\r\n") == std::string::npos) {
        int n = recv(c, b, sizeof b, 0);
        if (n <= 0)
            return;
        req.append(b, n);
    }
    std::string path = req.substr(4, req.find(' ', 4) - 4); // "GET <path> HTTP/1.1"
    std::lock_guard<std::mutex> l(g_gh_mu);
    std::string base = "http://127.0.0.1:" + std::to_string(g_gh_port);
    std::string repo = "/WoodyWizard/SporeCoop/releases";
    std::string ver = g_gh.tag.size() > 1 ? g_gh.tag.substr(1) : std::string();
    std::string status = "404 Not Found", extra, body;
    std::vector<uint8_t> bin;
    bool truncate = false;
    if (g_gh.fail_left > 0 && !g_gh.fail_path.empty() && path.size() >= g_gh.fail_path.size() &&
        path.compare(path.size() - g_gh.fail_path.size(), g_gh.fail_path.size(), g_gh.fail_path) == 0) {
        g_gh.fail_left--;
        g_gh.fail_hits++;
        if (g_gh.fail_status == 0)
            return; // the connection is closed without an answer
        if (g_gh.fail_status == -1)
            truncate = true;
        else {
            std::string head = "HTTP/1.1 " + std::to_string(g_gh.fail_status) + " Gateway Timeout\r\n" +
                               (g_gh.retry_after >= 0 ? "Retry-After: " + std::to_string(g_gh.retry_after) + "\r\n" : "") +
                               "Content-Length: 0\r\nConnection: close\r\n\r\n";
            send(c, head.data(), (int)head.size(), 0);
            return;
        }
    }
    if (path == "/repos" + repo + "/latest") {
        g_gh.api_hits++;
        if (g_gh.api_status == 200 && !g_gh.tag.empty()) {
            status = "200 OK";
            std::string dl = base + repo + "/download/" + g_gh.tag + "/";
            body = "{\"tag_name\":\"" + g_gh.tag + "\",\"html_url\":\"" + base + repo + "/tag/" + g_gh.tag +
                   "\",\"assets\":[{\"browser_download_url\":\"" + dl + "SporeCoop-" + ver +
                   ".pack\"},{\"browser_download_url\":\"" + dl + "SHA256SUMS.txt\"}]}";
        } else if (g_gh.api_status == 200) {
            status = "404 Not Found";
            body = "{\"message\":\"Not Found\"}";
        } else {
            status = std::to_string(g_gh.api_status) + (g_gh.api_status == 429 ? " Too Many Requests" : " Forbidden");
            body = "{\"message\":\"API rate limit exceeded for 127.0.0.1.\"}";
        }
    } else if (path == repo + "/latest") {
        g_gh.web_hits++;
        if (g_gh.web_status == 302 && !g_gh.tag.empty()) {
            status = "302 Found";
            extra = "Location: " + (g_gh.relative ? std::string() : base) + repo + "/tag/" + g_gh.tag + "\r\n";
        } else if (g_gh.web_status == 302) {
            status = "404 Not Found";
        } else
            status = std::to_string(g_gh.web_status) + " Refused";
    } else if (!g_gh.tag.empty() && path == repo + "/tag/" + g_gh.tag) {
        g_gh.tag_hits++;
        status = "200 OK";
        body = "<html>release " + g_gh.tag + "</html>";
    } else if (!g_gh.list.empty() && path.rfind("/repos" + repo + "?", 0) == 0) {
        g_gh.list_hits++;
        if (g_gh.api_status == 200) {
            status = "200 OK";
            body = "[";
            for (size_t i = 0; i < g_gh.list.size(); i++) {
                const auto& r = g_gh.list[i];
                std::string dl = base + repo + "/download/" + r.tag + "/";
                if (i)
                    body += ",";
                body += "{\"tag_name\":\"" + r.tag + "\",\"draft\":" + (r.draft ? "true" : "false") +
                        ",\"prerelease\":" + (r.prerelease ? "true" : "false") + ",\"html_url\":\"" + base + repo +
                        "/tag/" + r.tag + "\",\"assets\":[{\"browser_download_url\":\"" + dl + "SporeCoop-" +
                        r.version + ".pack\"},{\"browser_download_url\":\"" + dl + "SHA256SUMS.txt\"}]}";
            }
            body += "]";
        } else {
            status = std::to_string(g_gh.api_status) + (g_gh.api_status == 429 ? " Too Many Requests" : " Forbidden");
            body = "{\"message\":\"API rate limit exceeded for 127.0.0.1.\"}";
        }
    } else if (!g_gh.list.empty() && path == repo + ".atom") {
        g_gh.atom_hits++;
        int astat = g_gh.atom_status ? g_gh.atom_status : (g_gh.web_status == 302 ? 200 : g_gh.web_status);
        if (astat == 200) {
            status = "200 OK";
            body = "<?xml version=\"1.0\"?><feed>";
            for (const auto& r : g_gh.list)
                if (!r.draft)
                    body += "<entry><link rel=\"alternate\" href=\"" + base + repo + "/tag/" + r.tag + "\"/></entry>";
            body += "</feed>";
        } else
            status = std::to_string(astat) + " Refused";
    } else if (!g_gh.tag.empty() && path == repo + "/download/" + g_gh.tag + "/SHA256SUMS.txt") {
        g_gh.asset_hits++;
        status = "200 OK";
        body = g_gh.sums;
    } else if (!g_gh.tag.empty() && path == repo + "/download/" + g_gh.tag + "/SporeCoop-" + ver + ".pack") {
        g_gh.asset_hits++;
        status = "200 OK";
        bin = g_gh.pack;
    } else if (!g_gh.list.empty()) {
        for (const auto& r : g_gh.list) {
            if (path == repo + "/download/" + r.tag + "/SHA256SUMS.txt") {
                g_gh.asset_hits++;
                status = "200 OK";
                body = r.sums;
                break;
            }
            if (path == repo + "/download/" + r.tag + "/SporeCoop-" + r.version + ".pack") {
                g_gh.asset_hits++;
                status = "200 OK";
                bin = r.pack;
                break;
            }
        }
    }
    if (bin.empty())
        bin.assign(body.begin(), body.end());
    std::string head = "HTTP/1.1 " + status + "\r\n" + extra + "Content-Length: " + std::to_string(bin.size()) +
                       "\r\nConnection: close\r\n\r\n";
    send(c, head.data(), (int)head.size(), 0);
    if (truncate)
        bin.resize(bin.size() / 2); // Content-Length says the whole, half of it comes
    for (size_t at = 0; at < bin.size();) {
        int n = send(c, (const char*)bin.data() + at, (int)std::min<size_t>(bin.size() - at, 65536), 0);
        if (n <= 0)
            break;
        at += n;
    }
}

static DWORD WINAPI gh_serve(void*)
{
    for (;;) {
        SOCKET c = accept(g_gh_sock, nullptr, nullptr);
        if (c == INVALID_SOCKET)
            return 0;
        gh_answer(c);
        shutdown(c, SD_SEND);
        closesocket(c);
    }
}

static bool gh_start()
{
    WSADATA wd;
    WSAStartup(MAKEWORD(2, 2), &wd);
    g_gh_sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = 0;
    if (bind(g_gh_sock, (sockaddr*)&a, sizeof a) || listen(g_gh_sock, 8))
        return false;
    int len = sizeof a;
    getsockname(g_gh_sock, (sockaddr*)&a, &len);
    g_gh_port = ntohs(a.sin_port);
    CloseHandle(CreateThread(nullptr, 0, gh_serve, nullptr, 0, nullptr));
    return true;
}

// the release v<version> on the fake server; sums_ok false = SHA256SUMS.txt names another hash
static void gh_release(const std::string& version, const std::string& pack_version, bool sums_ok = true)
{
    std::lock_guard<std::mutex> l(g_gh_mu);
    g_gh.tag = "v" + version;
    g_gh.pack = upd::write_pack(make_pack(pack_version));
    std::string h = sums_ok ? upd::sha256_hex(g_gh.pack) : std::string(64, 'a');
    g_gh.sums = std::string(64, 'b') + "  SporeCoop-" + version + ".zip\n" + h + "  SporeCoop-" + version + ".pack\n" +
                std::string(64, 'c') + "  SporeCoopSetup.exe\n";
    g_gh.api_status = 403;
    g_gh.web_status = 302;
    g_gh.atom_status = 0;
    g_gh.relative = false;
    g_gh.api_hits = g_gh.web_hits = g_gh.asset_hits = g_gh.tag_hits = g_gh.list_hits = g_gh.atom_hits = 0;
    g_gh.list.clear();
    g_gh.fail_path.clear();
    g_gh.fail_left = g_gh.fail_hits = 0;
    g_gh.fail_status = 504;
    g_gh.retry_after = -1;
}

static void gh_fail(const std::string& path_end, int times, int status, int retry_after = -1)
{
    std::lock_guard<std::mutex> l(g_gh_mu);
    g_gh.fail_path = path_end;
    g_gh.fail_left = times;
    g_gh.fail_status = status;
    g_gh.retry_after = retry_after;
    g_gh.fail_hits = 0;
}

static std::string gh_api() { return "http://127.0.0.1:" + std::to_string(g_gh_port) + "/repos/WoodyWizard/SporeCoop/releases/latest"; }

static void test_web_fallback()
{
    printf("updater: the GitHub API refuses (403 / 429), the release page still works (BUG-0392)\n");
    if (g_gh_port == 0 && !gh_start()) {
        printf("  FAIL no local server\n");
        g_fail++;
        return;
    }
    CHECK(upd::web_latest_url("https://api.github.com/repos/WoodyWizard/SporeCoop/releases/latest") ==
          "https://github.com/WoodyWizard/SporeCoop/releases/latest");
    CHECK(upd::web_latest_url("https://example.com/repos/a/b/releases/latest").empty());
    upd::Release bad;
    CHECK(!upd::release_from_redirect("https://github.com/a/b/releases/latest", "https://github.com/a/b/releases/tag/v1/../../x", bad));
    // 1. the in-game check and the setup's check: 403 from the API
    gh_release("0.12.0", "0.12.0");
    upd::Release r;
    std::string err;
    bool ok = upd::latest_release(gh_api(), r, err);
    printf("  403: %s %s%s, the redirect %s\n", ok ? "found" : "FAILED:", ok ? r.version.c_str() : err.c_str(),
           ok && r.from_web ? " (from the release page)" : "", g_gh.tag_hits ? "was followed" : "was not followed");
    CHECK(ok && r.version == "0.12.0" && r.tag == "v0.12.0");
    CHECK(ok && r.pack_url == "http://127.0.0.1:" + std::to_string(g_gh_port) +
                                  "/WoodyWizard/SporeCoop/releases/download/v0.12.0/SporeCoop-0.12.0.pack");
    upd::Pack p;
    CHECK(ok && upd::download_pack(r, p, err) && p.version == "0.12.0");
    // 2. 429, a relative Location
    gh_release("0.12.1", "0.12.1");
    g_gh.api_status = 429;
    g_gh.relative = true;
    ok = upd::latest_release(gh_api(), r, err);
    CHECK(ok && r.version == "0.12.1");
    // 3. the checks stay: a pack that does not match SHA256SUMS.txt, a pack of another version
    gh_release("0.12.2", "0.12.2", false);
    ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
    printf("  bad checksum: %s\n", ok ? "accepted" : err.c_str());
    CHECK(!ok && err.find("checksum") != std::string::npos);
    gh_release("0.12.3", "0.9.0");
    ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
    printf("  wrong version: %s\n", ok ? "accepted" : err.c_str());
    CHECK(!ok);
    // 4. the API works: the page is not asked
    gh_release("0.12.4", "0.12.4");
    g_gh.api_status = 200;
    ok = upd::latest_release(gh_api(), r, err);
    CHECK(ok && r.version == "0.12.4" && !r.from_web && g_gh.web_hits == 0);
    // 5. the setup's install: no pack next to it, GitHub's API refuses
    gh_release("0.12.0", "0.12.0");
    std::wstring g = fake_game(L"web_install");
    inst::Options o;
    o.pack_dir = fresh_dir(L"web_install_dl"); // no pack: the release from "GitHub"
    o.api = gh_api();
    upd::ReleaseBox box;
    std::string msg;
    inst::Result res = inst::do_install(g, o, box, msg);
    printf("  setup: %s\n", msg.c_str());
    CHECK(res == inst::Result::Ok);
    CHECK(all_of_version(g, "0.12.0"));
    // 6. both refuse: the setup says how to install by hand
    gh_release("0.12.5", "0.12.5");
    g_gh.web_status = 403;
    upd::ReleaseBox box2;
    res = inst::do_install(g, o, box2, msg);
    printf("  both refuse: %s\n", msg.c_str());
    CHECK(res == inst::Result::Failed);
    CHECK(msg.find("install.bat") != std::string::npos || g_old);
    CHECK(all_of_version(g, "0.12.0"));
}

// the real setup (silent mode, as scripts and update_check.py run it) against the refusing API
static void test_setup_api403()
{
    printf("setup /S: the GitHub API answers 403 (BUG-0392)\n");
    if (!exists(setup_exe()) || (g_gh_port == 0 && !gh_start())) {
        printf("  FAIL no setup or no local server\n");
        g_fail++;
        return;
    }
    gh_release("0.13.0", "0.13.0");
    std::wstring g = fake_game(L"web_setup");
    std::wstring log = g + L"\\setup.log";
    std::wstring cmd = L"\"" + setup_exe() + L"\" /S \"/dir:" + g + L"\" /api:" + upd::widen(gh_api()) + L" \"/log:" + log +
                       L"\"" + (upd::g_web_fallback_fix ? L"" : L" /oldweb");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    DWORD code = 99;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
            TerminateProcess(pi.hProcess, 1);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    std::string l = get(log);
    printf("  exit %lu, log: %s", code, l.c_str());
    CHECK(code == 0);
    CHECK(all_of_version(g, "0.13.0"));
    printf("  requests: api %d, release page %d, assets %d\n", g_gh.api_hits, g_gh.web_hits, g_gh.asset_hits);
}

// ---------------- BUG-0755: a 504 / a dropped connection from GitHub's file host ----------------

static void test_retry()
{
    printf("updater: transient download failures are retried (BUG-0755)%s\n", upd::g_retry_fix ? "" : " [update.retry off]");
    if (g_gh_port == 0 && !gh_start()) {
        printf("  FAIL no local server\n");
        g_fail++;
        return;
    }
    upd::Release r;
    upd::Pack p;
    std::string err;
    auto pack_case = [&](const char* what, const std::string& path_end, int times, int status) {
        gh_release("0.14.0", "0.14.0");
        g_gh.api_status = 200;
        gh_fail(path_end, times, status);
        bool ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
        printf("  %s: %s (failed answers %d)\n", what, ok ? "downloaded" : err.c_str(), g_gh.fail_hits);
        return ok && p.version == "0.14.0";
    };
    // 1. the report: SHA256SUMS.txt answers 504 (twice), the third try works
    CHECK(pack_case("SHA256SUMS.txt 504 x2", "/SHA256SUMS.txt", 2, 504));
    // 2. the pack's connection is closed without an answer, twice
    CHECK(pack_case("pack: connection closed x2", ".pack", 2, 0));
    // 3. the pack's body breaks off halfway once (Content-Length not reached)
    CHECK(pack_case("pack: body broken off x1", ".pack", 1, -1));
    // 4. a 500 / 502 / 503 too
    CHECK(pack_case("pack: 503 x1", ".pack", 1, 503));
    // 5. the API answers 502 once: the API's answer, not the release page
    gh_release("0.14.1", "0.14.1");
    g_gh.api_status = 200;
    gh_fail("/releases/latest", 1, 502);
    bool ok = upd::latest_release(gh_api(), r, err);
    printf("  API 502 x1: %s%s\n", ok ? r.version.c_str() : err.c_str(), ok && r.from_web ? " (from the release page)" : "");
    CHECK(ok && r.version == "0.14.1" && !r.from_web);
    // 6. 429 with a short Retry-After: waited for; a long one (an hour): not waited for, the
    // release page answers at once (BUG-0392 stays)
    gh_release("0.14.2", "0.14.2");
    g_gh.api_status = 200;
    gh_fail("/repos/WoodyWizard/SporeCoop/releases/latest", 1, 429, 1);
    ok = upd::latest_release(gh_api(), r, err);
    CHECK(ok && !r.from_web && g_gh.api_hits == 1 && g_gh.fail_hits == 1);
    gh_release("0.14.3", "0.14.3");
    g_gh.api_status = 200;
    gh_fail("/repos/WoodyWizard/SporeCoop/releases/latest", 5, 429, 3600);
    DWORD t0 = GetTickCount();
    ok = upd::latest_release(gh_api(), r, err);
    printf("  API 429 Retry-After 3600: %s, %d API answers, %lu ms\n", ok ? (r.from_web ? "release page" : "API") : err.c_str(),
           g_gh.fail_hits, GetTickCount() - t0);
    CHECK(g_gh.fail_hits == 1 && (ok || !upd::g_web_fallback_fix));
    // 7. final answers are not retried: a 404 asked once, its error as before
    gh_release("0.14.4", "0.14.4");
    g_gh.api_status = 200;
    gh_fail("/SHA256SUMS.txt", 3, 404);
    ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
    printf("  SHA256SUMS.txt 404: %s (asked %d times)\n", ok ? "downloaded" : err.c_str(), g_gh.fail_hits);
    CHECK(!ok && g_gh.fail_hits == 1 && err.find("404") != std::string::npos && err.find("attempts") == std::string::npos);
    // 8. it stays broken: 3 attempts, then the last error and the count
    gh_release("0.14.5", "0.14.5");
    g_gh.api_status = 200;
    gh_fail("/SHA256SUMS.txt", 9, 504);
    ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
    printf("  SHA256SUMS.txt 504 x9: %s (asked %d times)\n", ok ? "downloaded" : err.c_str(), g_gh.fail_hits);
    CHECK(!ok && g_gh.fail_hits == 3 && err.find("504") != std::string::npos && err.find("after 3 attempts") != std::string::npos);
    // 9. the checksum check stays: a retried pack that does not match SHA256SUMS.txt is refused
    gh_release("0.14.6", "0.14.6", false);
    g_gh.api_status = 200;
    gh_fail(".pack", 1, 504);
    ok = upd::latest_release(gh_api(), r, err) && upd::download_pack(r, p, err);
    CHECK(!ok && err.find("checksum") != std::string::npos);
}

// the real setup (silent mode) while SHA256SUMS.txt answers 504 twice (its own retry, its log)
static void test_setup_retry()
{
    printf("setup /S: SHA256SUMS.txt answers 504 twice (BUG-0755)\n");
    if (!exists(setup_exe()) || (g_gh_port == 0 && !gh_start())) {
        printf("  FAIL no setup or no local server\n");
        g_fail++;
        return;
    }
    gh_release("0.15.0", "0.15.0");
    g_gh.api_status = 200;
    gh_fail("/SHA256SUMS.txt", 2, 504);
    std::wstring g = fake_game(L"retry_setup");
    std::wstring log = g + L"\\setup.log";
    std::wstring cmd = L"\"" + setup_exe() + L"\" /S \"/dir:" + g + L"\" /api:" + upd::widen(gh_api()) + L" \"/log:" + log +
                       L"\"" + (upd::g_retry_fix ? L"" : L" /oldretry");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    DWORD code = 99;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        if (WaitForSingleObject(pi.hProcess, 60000) != WAIT_OBJECT_0)
            TerminateProcess(pi.hProcess, 1);
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
    }
    std::string l = get(log);
    printf("  exit %lu, log: %s", code, l.c_str());
    CHECK(code == 0);
    CHECK(all_of_version(g, "0.15.0"));
    CHECK(l.find("attempt 2 of 3") != std::string::npos);
}

// ---------------- BUG-1545: version selector in SporeCoopSetup.exe ----------------

struct RelSpec {
    std::string ver;
    bool pre = false, draft = false;
};

static void gh_set_list(const std::vector<RelSpec>& specs, int api_status = 200)
{
    std::lock_guard<std::mutex> l(g_gh_mu);
    g_gh.list.clear();
    for (const auto& sp : specs) {
        FakeRel r;
        r.tag = "v" + sp.ver;
        r.version = sp.ver;
        r.prerelease = sp.pre;
        r.draft = sp.draft;
        r.pack = upd::write_pack(make_pack(sp.ver));
        std::string h = upd::sha256_hex(r.pack);
        r.sums = h + "  SporeCoop-" + sp.ver + ".pack\n";
        g_gh.list.push_back(std::move(r));
    }
    g_gh.tag.clear();
    g_gh.pack.clear();
    g_gh.sums.clear();
    for (const auto& r : g_gh.list)
        if (!r.draft && !r.prerelease) {
            g_gh.tag = r.tag;
            g_gh.pack = r.pack;
            g_gh.sums = r.sums;
            break;
        }
    g_gh.api_status = api_status;
    g_gh.web_status = 302;
    g_gh.atom_status = 0;
    g_gh.api_hits = g_gh.web_hits = g_gh.asset_hits = g_gh.tag_hits = g_gh.list_hits = g_gh.atom_hits = 0;
    g_gh.fail_path.clear();
    g_gh.fail_left = g_gh.fail_hits = 0;
}

static void test_version_picker()
{
    printf("setup: choose which version to install (BUG-1545)\n");
    if (!exists(setup_exe()) || (g_gh_port == 0 && !gh_start())) {
        printf("  FAIL no setup or no local server\n");
        g_fail++;
        return;
    }
    // 1. list_releases via API: skips drafts, keeps prerelease flag, default_release picks latest stable
    gh_set_list({{"0.8.1-draft", true, true}, {"0.8.0", true, false}, {"0.7.99.1", false, false}, {"0.7.17.1", false, false}}, 200);
    std::vector<upd::Release> list;
    std::string err;
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 3);
    CHECK(list.size() >= 3 && list[0].version == "0.8.0" && list[0].prerelease);
    CHECK(list.size() >= 3 && list[1].version == "0.7.99.1" && !list[1].prerelease && list[2].version == "0.7.17.1");
    const upd::Release* def = inst::default_release(list);
    CHECK(def && def->version == "0.7.99.1");
    // 2. list_releases with API 403 -> falls back to releases.atom (from_web = true)
    gh_set_list({{"0.8.0", false, false}, {"0.7.99.1", false, false}, {"0.7.17.1", false, false}}, 403);
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 3 && list[0].from_web && g_gh.atom_hits == 1);
    // 3. do_install with opt.version picks the older release even though 0.8.0 is latest
    std::wstring g = fake_game(L"verpick_inst");
    inst::Options o;
    o.pack_dir = fresh_dir(L"verpick_dl");
    o.api = gh_api();
    o.version = "0.7.17.1";
    upd::ReleaseBox box;
    std::string msg;
    inst::Result res = inst::do_install(g, o, box, msg);
    printf("  pick 0.7.17.1 (api 403 -> atom): %s\n", msg.c_str());
    CHECK(res == inst::Result::Ok && all_of_version(g, "0.7.17.1"));
    // 4. upgrade to 0.8.0, then pick 0.7.99.1: blocked as Older without downgrade, succeeds with downgrade
    o.version = "0.8.0";
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.0"));
    o.version = "0.7.99.1";
    std::string older, have;
    CHECK(inst::do_install(g, o, box, msg, {}, &older, &have) == inst::Result::Older && older == "0.7.99.1" && have == "0.8.0");
    o.downgrade = true;
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.7.99.1"));
    // 5. SporeCoopSetup.exe /S /version:0.7.17.1 /downgrade installs the requested older version
    gh_set_list({{"0.8.0", false, false}, {"0.7.99.1", false, false}, {"0.7.17.1", false, false}}, 200);
    std::wstring log = g + L"\\setup_verpick.log";
    std::wstring cmd = L"\"" + setup_exe() + L"\" /S \"/dir:" + g + L"\" /api:" + upd::widen(gh_api()) +
                       L" /version:0.7.17.1 /downgrade \"/log:" + log + L"\"" +
                       (inst::g_version_pick_fix ? L"" : L" /oldverpick");
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi));
    if (pi.hProcess) {
        CHECK(WaitForSingleObject(pi.hProcess, 30000) == WAIT_OBJECT_0);
        DWORD code = 99;
        GetExitCodeProcess(pi.hProcess, &code);
        CloseHandle(pi.hProcess);
        CloseHandle(pi.hThread);
        printf("  setup /S /version:0.7.17.1: exit %lu, %s", code, get(log).c_str());
        CHECK(code == 0 && all_of_version(g, "0.7.17.1"));
    }
    // 6. Real GUI window populates the version dropdown (ID_VERSION = 15) and installs the user's pick
    std::wstring g2 = fake_game(L"verpick_gui");
    std::wstring gcmd = L"\"" + setup_exe() + L"\" \"/dir:" + g2 + L"\" /api:" + upd::widen(gh_api()) +
                        (inst::g_version_pick_fix ? L"" : L" /oldverpick");
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", L"1"); // skip running-Spore check
    STARTUPINFOW si2{sizeof si2};
    si2.dwFlags = STARTF_USESHOWWINDOW;
    si2.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION pi2{};
    BOOL started = CreateProcessW(nullptr, gcmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si2, &pi2);
    SetEnvironmentVariableW(L"SPORECOOP_SETUP_TEST_DELAY", nullptr);
    CHECK(started);
    if (started) {
        HWND w = nullptr;
        for (int i = 0; i < 100 && !w; i++) {
            Sleep(100);
            w = setup_window(pi2.dwProcessId);
        }
        CHECK(w != nullptr);
        HWND cb = w ? GetDlgItem(w, 15) : nullptr; // ID_VERSION
        int count = 0;
        for (int i = 0; i < 100 && cb; i++) {
            count = (int)SendMessageW(cb, CB_GETCOUNT, 0, 0);
            if (count >= 3)
                break;
            Sleep(100);
        }
        printf("  GUI version dropdown items: %d\n", count);
        CHECK(count == 3);
        if (count >= 3) {
            SendMessageW(cb, CB_SETCURSEL, 2, 0); // 0.7.17.1
            SendMessageW(w, WM_COMMAND, MAKEWPARAM(15, CBN_SELCHANGE), (LPARAM)cb);
            HWND btn = GetDlgItem(w, 11); // ID_INSTALL
            wchar_t btxt[128] = {};
            GetWindowTextW(btn, btxt, 128);
            printf("  GUI button after selecting 0.7.17.1: %s\n", upd::narrow(btxt).c_str());
            CHECK(upd::narrow(btxt).find("0.7.17.1") != std::string::npos);
            PostMessageW(w, WM_COMMAND, MAKEWPARAM(11, BN_CLICKED), (LPARAM)btn);
            for (int i = 0; i < 150 && upd::installed_version(g2) != "0.7.17.1"; i++)
                Sleep(100);
            CHECK(all_of_version(g2, "0.7.17.1"));
        }
        if (w) {
            for (int i = 0; i < 50 && WaitForSingleObject(pi2.hProcess, 100) != WAIT_OBJECT_0; i++)
                PostMessageW(w, WM_CLOSE, 0, 0);
        }
        if (WaitForSingleObject(pi2.hProcess, 1000) != WAIT_OBJECT_0)
            TerminateProcess(pi2.hProcess, 1);
        CloseHandle(pi2.hProcess);
        CloseHandle(pi2.hThread);
    }
}

// BUG-2184: Atom feed without a verified /releases/latest redirect must not silently promote a preview
static void test_atom_unverified_default()
{
    printf("updater: unverified Atom feed never promotes a preview as default (BUG-2184)\n");
    if (g_gh_port == 0 && !gh_start()) {
        printf("  FAIL no local server\n");
        g_fail++;
        return;
    }
    std::vector<upd::Release> list;
    std::string err;

    // 1. Control: API 403, Atom 200 (0.9.0-rc1 then 0.8.15), /releases/latest 302 -> 0.8.15
    gh_set_list({{"0.9.0-rc1", true, false}, {"0.8.15", false, false}}, 403);
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 2);
    CHECK(list[0].version == "0.9.0-rc1" && list[0].prerelease && !list[0].unverified_stable);
    CHECK(list[1].version == "0.8.15" && !list[1].prerelease && !list[1].unverified_stable);
    const upd::Release* def = inst::default_release(list);
    CHECK(def && def->version == "0.8.15");

    // 2. Regression: API 403, Atom 200 (0.9.0-rc1 then 0.8.15), /releases/latest redirect FAILS (503)
    gh_set_list({{"0.9.0-rc1", true, false}, {"0.8.15", false, false}}, 403);
    {
        std::lock_guard<std::mutex> l(g_gh_mu);
        g_gh.atom_status = 200;
        g_gh.web_status = 503;
    }
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 2);
    CHECK(list[0].version == "0.9.0-rc1" && list[0].prerelease && list[0].unverified_stable);
    CHECK(list[1].version == "0.8.15" && !list[1].prerelease && list[1].unverified_stable);
    CHECK(inst::default_release(list) == nullptr);
    // Default (no /version:) install fails safely rather than silently installing 0.9.0-rc1
    std::wstring g = fake_game(L"bug2184_unverified");
    inst::Options o;
    o.pack_dir = fresh_dir(L"bug2184_dl");
    o.api = gh_api();
    upd::ReleaseBox box;
    std::string msg;
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Failed);
    CHECK(upd::installed_version(g).empty());
    // Explicit preview selection still succeeds when the user asks for 0.9.0-rc1 directly
    o.version = "0.9.0-rc1";
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.9.0-rc1"));
    CHECK(!box.get().ok && box.get().releases.size() == 2);
    // Explicit stable selection (0.8.15) with downgrade also succeeds
    o.version = "0.8.15";
    o.downgrade = true;
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.15"));

    // 3. Unhyphenated Atom head when redirect fails: still unverified, never auto-promoted
    gh_set_list({{"0.9.0", true, false}, {"0.8.15", false, false}}, 403);
    {
        std::lock_guard<std::mutex> l(g_gh_mu);
        g_gh.atom_status = 200;
        g_gh.web_status = 403;
    }
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 2);
    CHECK(list[0].unverified_stable && list[1].unverified_stable);
    CHECK(inst::default_release(list) == nullptr);

    // 4. API 200 with ONLY prereleases (no known stable release): default_release is nullptr, explicit preview works
    gh_set_list({{"0.9.0-rc1", true, false}, {"0.9.0-beta1", true, false}}, 200);
    CHECK(upd::list_releases(gh_api(), list, err) && list.size() == 2);
    CHECK(inst::default_release(list) == nullptr);
    std::wstring g2 = fake_game(L"bug2184_preonly");
    inst::Options o2;
    o2.pack_dir = fresh_dir(L"bug2184_dl2");
    o2.api = gh_api();
    upd::ReleaseBox box2;
    CHECK(inst::do_install(g2, o2, box2, msg) == inst::Result::Failed);
    CHECK(upd::installed_version(g2).empty());
    o2.version = "0.9.0-rc1";
    CHECK(inst::do_install(g2, o2, box2, msg) == inst::Result::Ok && all_of_version(g2, "0.9.0-rc1"));
}

// BUG-2179: explicit /version resolves against all local pack candidates with header verification before online lookup
static void test_offline_version_pack_selection()
{
    printf("setup: offline /version matches local pack even when a newer pack is present (BUG-2179)\n");
    if (g_gh_port == 0 && !gh_start()) {
        printf("  FAIL no local server\n");
        g_fail++;
        return;
    }
    auto reset_offline_gh = [&]() {
        gh_release("0.8.15", "0.8.15");
        std::lock_guard<std::mutex> l(g_gh_mu);
        g_gh.api_status = 403;
        g_gh.web_status = 503;
        g_gh.atom_status = 503;
    };

    // 1. Both creation orders of {0.8.13, 0.8.15}: explicit 0.8.13 installs offline with 0 HTTP requests;
    //    omitted version still picks newest (0.8.15) offline with 0 HTTP requests
    for (int order = 0; order < 2; order++) {
        std::wstring dir = fresh_dir(order == 0 ? L"bug2179_a" : L"bug2179_b");
        if (order == 0) {
            put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
            put_bytes(dir + L"\\SporeCoop-0.8.15.pack", upd::write_pack(make_pack("0.8.15")));
        } else {
            put_bytes(dir + L"\\SporeCoop-0.8.15.pack", upd::write_pack(make_pack("0.8.15")));
            put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        }
        reset_offline_gh();
        std::wstring g = fake_game(order == 0 ? L"bug2179_g0" : L"bug2179_g1");
        inst::Options o;
        o.pack_dir = dir;
        o.api = gh_api();
        o.version = "0.8.13";
        CHECK(inst::local_pack(o) == dir + L"\\SporeCoop-0.8.13.pack");
        upd::ReleaseBox box;
        std::string msg;
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.13"));
        CHECK(g_gh.api_hits == 0 && g_gh.list_hits == 0 && g_gh.atom_hits == 0 && g_gh.web_hits == 0);

        // Control: omitted /version selects newest local pack (0.8.15) offline
        o.version.clear();
        CHECK(inst::local_pack(o) == dir + L"\\SporeCoop-0.8.15.pack");
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.15"));
        CHECK(g_gh.api_hits == 0 && g_gh.list_hits == 0 && g_gh.atom_hits == 0 && g_gh.web_hits == 0);

        // Downgrade check preserved offline when requesting 0.8.13 over installed 0.8.15
        o.version = "0.8.13";
        std::string older, have;
        CHECK(inst::do_install(g, o, box, msg, {}, &older, &have) == inst::Result::Older && older == "0.8.13" &&
              have == "0.8.15");
        CHECK(all_of_version(g, "0.8.15"));
        CHECK(g_gh.api_hits == 0 && g_gh.list_hits == 0 && g_gh.atom_hits == 0 && g_gh.web_hits == 0);
        o.downgrade = true;
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.13"));
        CHECK(g_gh.api_hits == 0 && g_gh.list_hits == 0 && g_gh.atom_hits == 0 && g_gh.web_hits == 0);
    }

    // 2. Explicit /pack priority preserved even when /version and newer packs exist
    {
        std::wstring dir = fresh_dir(L"bug2179_packprio");
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        put_bytes(dir + L"\\SporeCoop-0.8.15.pack", upd::write_pack(make_pack("0.8.15")));
        std::wstring g = fake_game(L"bug2179_gp");
        inst::Options o;
        o.pack_dir = dir;
        o.pack = dir + L"\\SporeCoop-0.8.13.pack";
        o.version = "0.8.15";
        o.api = "http://127.0.0.1:9/";
        upd::ReleaseBox box;
        std::string msg;
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.13"));
    }

    // 3. Mismatched header, corrupt file, or missing target cannot silently substitute 0.8.15
    for (int mode = 0; mode < 3; mode++) {
        std::wstring dir = fresh_dir(mode == 0 ? L"bug2179_mismatch" : mode == 1 ? L"bug2179_corrupt" : L"bug2179_missing");
        put_bytes(dir + L"\\SporeCoop-0.8.15.pack", upd::write_pack(make_pack("0.8.15")));
        if (mode == 0)
            put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.15"))); // mismatched header!
        else if (mode == 1)
            put(dir + L"\\SporeCoop-0.8.13.pack", "NOT_A_VALID_SCUP_PACK"); // corrupt header!
        std::wstring g = fake_game(mode == 0 ? L"bug2179_gm" : mode == 1 ? L"bug2179_gc" : L"bug2179_gn");
        inst::Options o;
        o.pack_dir = dir;
        o.version = "0.8.13";
        o.api = "http://127.0.0.1:9/"; // offline
        CHECK(inst::local_pack(o).empty());
        upd::ReleaseBox box;
        std::string msg;
        CHECK(inst::do_install(g, o, box, msg) == inst::Result::Failed);
        CHECK(upd::installed_version(g).empty());
    }

    // 4. Real SporeCoopSetup.exe /S /version:0.8.13 offline beside both 0.8.13 and 0.8.15 packs
    if (exists(setup_exe())) {
        std::wstring dir = fresh_dir(L"bug2179_cli");
        std::wstring setup_copy = dir + L"\\SporeCoopSetup.exe";
        CHECK(CopyFileW(setup_exe().c_str(), setup_copy.c_str(), FALSE));
        put_bytes(dir + L"\\SporeCoop-0.8.15.pack", upd::write_pack(make_pack("0.8.15")));
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        std::wstring g = fake_game(L"bug2179_cli_g");
        std::wstring log = dir + L"\\setup.log";
        std::wstring cmd = L"\"" + setup_copy + L"\" /S \"/dir:" + g +
                           L"\" /version:0.8.13 /api:http://127.0.0.1:9/ \"/log:" + log + L"\"";
        STARTUPINFOW si{sizeof si};
        PROCESS_INFORMATION pi{};
        DWORD code = 99;
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
            if (WaitForSingleObject(pi.hProcess, 30000) != WAIT_OBJECT_0)
                TerminateProcess(pi.hProcess, 1);
            GetExitCodeProcess(pi.hProcess, &code);
            CloseHandle(pi.hProcess);
            CloseHandle(pi.hThread);
        }
        printf("  setup /S /version:0.8.13 offline with 0.8.15 present: exit %lu, %s", code, get(log).c_str());
        CHECK(code == 0 && all_of_version(g, "0.8.13"));
    }
}

// BUG-2180: explicit /version survives async release list refresh with a local older pack beside Setup;
// unavailable requested version stays blocked until the user makes an explicit choice
static void test_setup_explicit_version_gui()
{
    printf("setup: explicit /version preserved across async list load with local pack (BUG-2180)\n");
    if (!exists(setup_exe()) || (g_gh_port == 0 && !gh_start())) {
        printf("  FAIL no setup or no local server\n");
        g_fail++;
        return;
    }
    // 1. Copy SporeCoopSetup.exe next to local SporeCoop-0.8.13.pack, serve [0.8.15, 0.8.13] from fake GitHub,
    //    launch GUI with /version:0.8.15 -> after list load, Install button selects 0.8.15 and installs 0.8.15
    std::wstring dir = fresh_dir(L"bug2180_gui_dir");
    std::wstring setup_copy = dir + L"\\SporeCoopSetup.exe";
    CHECK(CopyFileW(setup_exe().c_str(), setup_copy.c_str(), FALSE));
    put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
    gh_set_list({{"0.8.15", false, false}, {"0.8.13", false, false}}, 200);

    std::wstring g1 = fake_game(L"bug2180_g1");
    std::wstring orig_setup = g_setup;
    g_setup = setup_copy;
    {
        PROCESS_INFORMATION pi{};
        HWND w = start_setup(L"\"/dir:" + g1 + L"\" /version:0.8.15 /api:" + upd::widen(gh_api()), pi);
        CHECK(w != nullptr);
        if (w) {
            HWND btn = GetDlgItem(w, 11); // ID_INSTALL
            std::string btxt;
            for (int i = 0; i < 100; i++) {
                wchar_t b[128] = {};
                GetWindowTextW(btn, b, 128);
                btxt = upd::narrow(b);
                if (btxt.find("0.8.15") != std::string::npos && IsWindowEnabled(btn)) {
                    HWND cb = GetDlgItem(w, 15);
                    if (cb && SendMessageW(cb, CB_GETCOUNT, 0, 0) >= 2)
                        break;
                }
                Sleep(100);
            }
            printf("  GUI /version:0.8.15 with local 0.8.13 button: %s\n", btxt.c_str());
            CHECK(btxt.find("0.8.15") != std::string::npos && IsWindowEnabled(btn));
            PostMessageW(w, WM_COMMAND, MAKEWPARAM(11, BN_CLICKED), (LPARAM)btn);
            for (int i = 0; i < 150 && upd::installed_version(g1) != "0.8.15"; i++)
                Sleep(100);
            CHECK(all_of_version(g1, "0.8.15"));
        }
        stop_setup(w, pi);
    }

    // 2. Launch GUI with unavailable /version:0.8.99 and local 0.8.13 beside Setup -> Install stays disabled
    //    and never silently installs provisional 0.8.13
    std::wstring g2 = fake_game(L"bug2180_g2");
    {
        PROCESS_INFORMATION pi{};
        HWND w = start_setup(L"\"/dir:" + g2 + L"\" /version:0.8.99 /api:" + upd::widen(gh_api()), pi);
        CHECK(w != nullptr);
        if (w) {
            HWND cb = GetDlgItem(w, 15);
            HWND btn = GetDlgItem(w, 11);
            bool saw_unavail = false;
            for (int i = 0; i < 100 && cb; i++) {
                wchar_t txt[256] = {};
                SendMessageW(cb, CB_GETLBTEXT, 0, (LPARAM)txt);
                if (upd::narrow(txt).find("unavailable") != std::string::npos) {
                    saw_unavail = true;
                    break;
                }
                Sleep(100);
            }
            printf("  GUI /version:0.8.99 unavailable=%d install_enabled=%d\n", (int)saw_unavail,
                   btn ? (int)IsWindowEnabled(btn) : -1);
            CHECK(saw_unavail && btn && !IsWindowEnabled(btn));
            // Even a forced WM_COMMAND click must not install local 0.8.13
            PostMessageW(w, WM_COMMAND, MAKEWPARAM(11, BN_CLICKED), (LPARAM)btn);
            Sleep(500);
            CHECK(upd::installed_version(g2).empty());
        }
        stop_setup(w, pi);
    }
    g_setup = orig_setup;
}

// BUG-2183: downgrade confirmation retry stays bound to the confirmed job's root, exact target, and installed version
static void test_downgrade_confirmation_binding()
{
    printf("setup: downgrade confirmation ignores concurrent WM_INFO refresh and revalidates state (BUG-2183)\n");
    if (g_gh_port == 0 && !gh_start()) {
        printf("  FAIL no local server\n");
        g_fail++;
        return;
    }
    auto apply_retry_opts = [](const inst::Options& base, const inst::DowngradeOptions& d) {
        inst::Options out = base;
        out.pack = d.pack;
        out.version = d.version;
        out.downgrade = d.downgrade;
        out.expected_version = d.expected_version;
        out.expected_installed = d.expected_installed;
        out.has_pinned_release = d.has_pinned_release;
        out.pinned_release = d.pinned_release;
        return out;
    };

    // 1. Exact reported scenario: 0.8.15 installed, local 0.8.13 beside setup; WM_INFO delivers 0.8.14
    //    between Job 1 (Older 0.8.13) and Yes -> retry MUST install 0.8.13, never 0.8.14
    for (bool inject_refresh : {false, true}) {
        std::wstring g = fake_game(inject_refresh ? L"bug2183_ref1" : L"bug2183_ref0");
        std::wstring dir = fresh_dir(inject_refresh ? L"bug2183_dl1" : L"bug2183_dl0");
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        put_bytes(dir + L"\\init.pack", upd::write_pack(make_pack("0.8.15")));
        gh_set_list({{"0.8.14", false, false}}, 200);
        upd::ReleaseBox box;
        std::string msg;
        {
            inst::Options init;
            init.pack = dir + L"\\init.pack";
            CHECK(inst::do_install(g, init, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.15"));
        }
        inst::VersionPickerState picker;
        inst::rebuild_version_picker(picker, box.get(), inst::local_pack_versions(dir), "", true);
        CHECK(picker.effective_version == "0.8.13");

        inst::Options j1_opt;
        j1_opt.pack_dir = dir;
        j1_opt.api = gh_api();
        std::string block_reason;
        CHECK(inst::build_gui_install_options("", picker, true, j1_opt.pack, j1_opt.version, block_reason));
        std::string older, have;
        inst::ResolvedTarget target;
        CHECK(inst::do_install(g, j1_opt, box, msg, {}, &older, &have, &target) == inst::Result::Older);
        CHECK(older == "0.8.13" && have == "0.8.15" && target.pack_path == dir + L"\\SporeCoop-0.8.13.pack");

        if (inject_refresh) {
            upd::ReleaseInfo info;
            info.done = true;
            std::string lerr;
            CHECK(upd::list_releases(gh_api(), info.releases, lerr));
            const upd::Release* def = inst::default_release(info.releases);
            CHECK(def && def->version == "0.8.14");
            info.rel = *def;
            info.ok = true;
            box.merge(info);
            inst::rebuild_version_picker(picker, box.get(), inst::local_pack_versions(dir), "", true);
            CHECK(picker.effective_version == "0.8.14");
        }

        inst::DowngradeConfirmation conf{g, {j1_opt.pack, j1_opt.version, j1_opt.downgrade, {}, {}, false, {}}, target};
        inst::DowngradeOptions retry_d;
        std::string reason;
        CHECK(inst::prepare_downgrade_retry(conf, g, upd::installed_version(g), retry_d, reason) ==
              inst::DowngradeRetryAction::Proceed);
        inst::Options retry_opt = apply_retry_opts(j1_opt, retry_d);
        CHECK(inst::do_install(g, retry_opt, box, msg) == inst::Result::Ok);
        CHECK(all_of_version(g, "0.8.13"));
    }

    // 2. Online release 0.8.13 confirmed while server/box refresh to 0.8.14 -> pinned release applies 0.8.13
    {
        std::wstring g = fake_game(L"bug2183_remote");
        std::wstring dir = fresh_dir(L"bug2183_remote_dl");
        put_bytes(dir + L"\\init.pack", upd::write_pack(make_pack("0.8.15")));
        upd::ReleaseBox box;
        std::string msg;
        {
            inst::Options init;
            init.pack = dir + L"\\init.pack";
            CHECK(inst::do_install(g, init, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.15"));
        }
        gh_set_list({{"0.8.13", false, false}}, 200);
        inst::Options j1_opt;
        j1_opt.pack_dir = fresh_dir(L"bug2183_empty");
        j1_opt.api = gh_api();
        std::string older, have;
        inst::ResolvedTarget target;
        CHECK(inst::do_install(g, j1_opt, box, msg, {}, &older, &have, &target) == inst::Result::Older);
        CHECK(older == "0.8.13" && target.has_release && target.release.version == "0.8.13");
        // Refresh box to 0.8.14 while keeping 0.8.13 asset downloadable
        gh_set_list({{"0.8.14", false, false}, {"0.8.13", false, false}}, 200);
        upd::ReleaseInfo info;
        info.done = info.ok = true;
        std::string lerr;
        CHECK(upd::list_releases(gh_api(), info.releases, lerr));
        info.rel = *inst::default_release(info.releases);
        box.merge(info);
        inst::DowngradeConfirmation conf{g, {j1_opt.pack, j1_opt.version, false, {}, {}, false, {}}, target};
        inst::DowngradeOptions retry_d;
        std::string reason;
        CHECK(inst::prepare_downgrade_retry(conf, g, upd::installed_version(g), retry_d, reason) ==
              inst::DowngradeRetryAction::Proceed);
        inst::Options retry_opt = apply_retry_opts(j1_opt, retry_d);
        CHECK(inst::do_install(g, retry_opt, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.13"));
    }

    // 3. Revalidation catches pack substitution, installed-version drift, and root change
    {
        std::wstring g = fake_game(L"bug2183_drift");
        std::wstring g_other = fake_game(L"bug2183_other");
        std::wstring dir = fresh_dir(L"bug2183_drift_dl");
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        put_bytes(dir + L"\\init.pack", upd::write_pack(make_pack("0.8.15")));
        upd::ReleaseBox box;
        std::string msg;
        {
            inst::Options init;
            init.pack = dir + L"\\init.pack";
            CHECK(inst::do_install(g, init, box, msg) == inst::Result::Ok && all_of_version(g, "0.8.15"));
        }
        inst::Options j1_opt;
        j1_opt.pack_dir = dir;
        j1_opt.api = "http://127.0.0.1:9/";
        std::string older, have;
        inst::ResolvedTarget target;
        CHECK(inst::do_install(g, j1_opt, box, msg, {}, &older, &have, &target) == inst::Result::Older);
        inst::DowngradeConfirmation conf{g, {j1_opt.pack, j1_opt.version, false, {}, {}, false, {}}, target};
        inst::DowngradeOptions retry_d;
        std::string reason;
        // Root changed -> Cancel
        CHECK(inst::prepare_downgrade_retry(conf, g_other, upd::installed_version(g), retry_d, reason) ==
              inst::DowngradeRetryAction::Cancel);
        // Proceed prepares pinned retry_opt, then simulate on-disk drift before worker applies:
        CHECK(inst::prepare_downgrade_retry(conf, g, upd::installed_version(g), retry_d, reason) ==
              inst::DowngradeRetryAction::Proceed);
        inst::Options retry_opt = apply_retry_opts(j1_opt, retry_d);
        // (a) Pack file swapped to 0.8.14 on disk -> refused, 0.8.15 stays intact
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.14")));
        CHECK(inst::do_install(g, retry_opt, box, msg) == inst::Result::Failed && all_of_version(g, "0.8.15"));
        // Restore valid 0.8.13 pack, then upgrade installed version on disk to 0.8.16 -> returns Older (reconfirm)
        put_bytes(dir + L"\\SporeCoop-0.8.13.pack", upd::write_pack(make_pack("0.8.13")));
        put(g + L"\\SporebinEP1\\mods\\sporecoop.version", "0.8.16\n");
        std::string older2, have2;
        CHECK(inst::do_install(g, retry_opt, box, msg, {}, &older2, &have2) == inst::Result::Older &&
              older2 == "0.8.13" && have2 == "0.8.16");
        CHECK(upd::installed_version(g) == "0.8.16");
        // Remove installed version on disk -> returns Failed safely (does not apply under stale consent)
        DeleteFileW((g + L"\\SporebinEP1\\mods\\sporecoop.version").c_str());
        CHECK(inst::do_install(g, retry_opt, box, msg) == inst::Result::Failed && upd::installed_version(g).empty());
    }
}

// ---------------- BUG-0851: the uninstaller ----------------

// a fake game with SporeCoop 0.9.0 installed by do_install, the release's symbol file names and a
// symbol file of the player's own
static std::wstring installed_game(const wchar_t* name)
{
    std::wstring g = fake_game(name);
    std::wstring dir = fresh_dir((std::wstring(name) + L"_dl").c_str());
    put_bytes(dir + L"\\p.pack", upd::write_pack(make_pack("0.9.0")));
    inst::Options o;
    o.pack = dir + L"\\p.pack";
    o.pack_dir = dir;
    upd::ReleaseBox box;
    std::string msg;
    CHECK(inst::do_install(g, o, box, msg) == inst::Result::Ok);
    std::wstring sym = g + L"\\SporebinEP1\\mods\\sporekit\\symbols\\";
    put(sym + L"overrides_dc04aee5.sym", "ours");
    put(sym + L"mine.sym", "the player's own");
    return g;
}

struct LockHold {
    std::wstring root;
    HANDLE go, done;
};
static DWORD WINAPI lock_holder(void* a)
{
    auto* l = (LockHold*)a;
    void* h = nullptr;
    upd::try_update_lock(l->root, &h);
    SetEvent(l->go);
    WaitForSingleObject(l->done, 20000);
    upd::release_update_lock(h);
    return 0;
}

static void test_uninstall()
{
    printf("setup: uninstall (BUG-0851)\n");
    std::string msg;
    // (a) steam_api.dll missing (an antivirus took the loader), steam_api_orig.dll there
    std::wstring g = installed_game(L"un_a"), bin = g + L"\\SporebinEP1";
    DeleteFileW((bin + L"\\steam_api.dll").c_str());
    bool ok = inst::do_uninstall(g, msg);
    printf("  (a) loader missing: %d, %s\n", ok, msg.c_str());
    CHECK(ok && get(bin + L"\\steam_api.dll") == "the game's steam api");
    CHECK(!exists(bin + L"\\steam_api_orig.dll"));
    // (b) coop.dll held open (a running game): not "removed"; the next try after it is closed is
    g = installed_game(L"un_b"), bin = g + L"\\SporebinEP1";
    HANDLE f = CreateFileW((bin + L"\\mods\\coop.dll").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(f != INVALID_HANDLE_VALUE);
    ok = inst::do_uninstall(g, msg);
    printf("  (b) coop.dll in use: %d, %s\n", ok, msg.c_str());
    CHECK(!ok && msg.find("coop.dll") != std::string::npos);
    CHECK(get(bin + L"\\steam_api.dll") == "the game's steam api"); // the game starts without the mod
    CHECK(inst::has_sporecoop(g)); // the setup still offers Uninstall
    CloseHandle(f);
    ok = inst::do_uninstall(g, msg);
    CHECK(ok && !exists(bin + L"\\mods\\coop.dll") && !inst::has_sporecoop(g));
    // (c) only SporeCoop's symbol files go
    printf("  (c) symbols: ours %s, the player's %s\n", exists(bin + L"\\mods\\sporekit\\symbols\\overrides_dc04aee5.sym") ? "kept" : "removed",
           exists(bin + L"\\mods\\sporekit\\symbols\\mine.sym") ? "kept" : "removed");
    CHECK(!exists(bin + L"\\mods\\sporekit\\symbols\\overrides_dc04aee5.sym"));
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\mine.sym") == "the player's own");
    // (d) another update holds the folder's lock: nothing changes
    g = installed_game(L"un_d"), bin = g + L"\\SporebinEP1";
    LockHold l{g, CreateEventW(nullptr, TRUE, FALSE, nullptr), CreateEventW(nullptr, TRUE, FALSE, nullptr)};
    HANDLE t = CreateThread(nullptr, 0, lock_holder, &l, 0, nullptr);
    WaitForSingleObject(l.go, 5000);
    ok = inst::do_uninstall(g, msg);
    printf("  (d) update lock held: %d, %s\n", ok, msg.c_str());
    CHECK(!ok && upd::is_loader(bin + L"\\steam_api.dll") && exists(bin + L"\\mods\\coop.dll"));
    SetEvent(l.done);
    WaitForSingleObject(t, 20000);
    CloseHandle(t);
    CloseHandle(l.go);
    CloseHandle(l.done);
    CHECK(inst::do_uninstall(g, msg) && get(bin + L"\\steam_api.dll") == "the game's steam api");
    // (e) the loader in place and no backup of the game's file: refused, nothing removed
    g = installed_game(L"un_e"), bin = g + L"\\SporebinEP1";
    DeleteFileW((bin + L"\\steam_api_orig.dll").c_str());
    ok = inst::do_uninstall(g, msg);
    printf("  (e) no steam_api_orig.dll: %d, %s\n", ok, msg.c_str());
    CHECK(!ok && exists(bin + L"\\mods\\coop.dll") && exists(bin + L"\\sporekit.dll"));
    // (f) a half removed install (the version file gone): the setup still offers Uninstall
    g = installed_game(L"un_f"), bin = g + L"\\SporebinEP1";
    DeleteFileW((bin + L"\\mods\\sporecoop.version").c_str());
    CHECK(inst::has_sporecoop(g));
    // (g) not a game folder
    std::wstring nog = fresh_dir(L"un_g");
    CHECK(!inst::do_uninstall(nog, msg));
    // (h) INF-06 + INF-11: read-only installed files, mods\.shadow\*, and SporeCoop-owned staging siblings
    g = installed_game(L"un_ro_shadow"), bin = g + L"\\SporebinEP1";
    std::wstring shadow = bin + L"\\mods\\.shadow";
    CreateDirectoryW(shadow.c_str(), nullptr);
    put(shadow + L"\\coop.i1.1.dll", "shadow dll");
    put(bin + L"\\sporekit.dll.new", "orphan new");
    put(bin + L"\\mods\\coop.dll.sporecoop-tmp", "orphan tmp");
    put(bin + L"\\mods\\sporekit\\symbols\\mine.sym.new", "other mod staging");
    SetFileAttributesW((bin + L"\\sporekit.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((bin + L"\\mods\\coop.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((g + L"\\Data\\SporeCoop.package").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((shadow + L"\\coop.i1.1.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((bin + L"\\sporekit.dll.new").c_str(), FILE_ATTRIBUTE_READONLY);
    ok = inst::do_uninstall(g, msg);
    printf("  (h) read-only + .shadow + staging: %d, %s\n", ok, msg.c_str());
    CHECK(ok);
    CHECK(!exists(bin + L"\\sporekit.dll") && !exists(bin + L"\\mods\\coop.dll"));
    CHECK(!exists(g + L"\\Data\\SporeCoop.package"));
    CHECK(!exists(shadow + L"\\coop.i1.1.dll") && !exists(shadow));
    CHECK(!exists(bin + L"\\sporekit.dll.new") && !exists(bin + L"\\mods\\coop.dll.sporecoop-tmp"));
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\mine.sym") == "the player's own");
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\mine.sym.new") == "other mod staging");

    // (i) INF-06: read-only targets during apply_pack and sc_apply_pending
    g = installed_game(L"ro_upd"), bin = g + L"\\SporebinEP1";
    SetFileAttributesW((bin + L"\\sporekit.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((bin + L"\\mods\\coop.dll").c_str(), FILE_ATTRIBUTE_READONLY);
    std::string uerr;
    CHECK(upd::apply_pack(g, make_pack("0.9.1"), uerr) && all_of_version(g, "0.9.1"));
    std::wstring pkg = g + L"\\Data\\SporeCoop.package";
    put(pkg + L".new", "PENDING_NEW_PKG");
    put(bin + L"\\mods\\sporecoop.pending", "Data/SporeCoop.package\n");
    SetFileAttributesW(pkg.c_str(), FILE_ATTRIBUTE_READONLY);
    SetFileAttributesW((bin + L"\\mods\\sporecoop.pending").c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(sc_apply_pending(g.c_str(), 1) == 0 && get(pkg) == "PENDING_NEW_PKG");
    CHECK(!exists(bin + L"\\mods\\sporecoop.pending"));

    // (j) INF-11: ReleaseBox::merge preserves populated releases list when merging a latest-only ReleaseInfo
    {
        upd::ReleaseBox rbox;
        upd::ReleaseInfo full;
        full.ok = full.done = true;
        full.rel.version = "0.9.0";
        full.releases.push_back(full.rel);
        upd::Release old_r;
        old_r.version = "0.8.0";
        full.releases.push_back(old_r);
        rbox.set(full);
        upd::ReleaseInfo latest_only;
        latest_only.ok = latest_only.done = true;
        latest_only.rel.version = "0.9.1";
        CHECK(rbox.merge(latest_only));
        upd::ReleaseInfo merged = rbox.get();
        CHECK(merged.ok && merged.rel.version == "0.9.1" && merged.releases.size() == 2);
    }
}

// BUG-0851: uninstall.bat copied steam_api_orig.dll over any steam_api.dll (also one Steam had put
// back) and left mods\coop.dll; now it runs the setup next to it, else checks the loader itself
static void test_uninstall_bat()
{
    printf("uninstall.bat (BUG-0851)\n");
    if (g_ubat.empty()) {
        printf("  (skipped: no --ubat)\n");
        return;
    }
    // 1. no setup next to it, Steam put its steam_api.dll back over the loader
    std::wstring g = installed_game(L"ubat1"), bin = g + L"\\SporebinEP1";
    CHECK(CopyFileW(g_ubat.c_str(), (bin + L"\\uninstall.bat").c_str(), FALSE));
    put(bin + L"\\steam_api.dll", "the game's steam api, updated by Steam");
    CHECK(run_bat(bin, L"uninstall.bat"));
    printf("  1. no setup, Steam's file: steam_api.dll='%s' coop.dll %s\n", get(bin + L"\\steam_api.dll").c_str(),
           exists(bin + L"\\mods\\coop.dll") ? "left" : "removed");
    CHECK(get(bin + L"\\steam_api.dll") == "the game's steam api, updated by Steam");
    CHECK(!exists(bin + L"\\mods\\coop.dll") && !exists(bin + L"\\sporekit.dll"));
    CHECK(!exists(g + L"\\Data\\SporeCoop.package"));
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\mine.sym") == "the player's own");
    // 2. no setup, the loader in place: the game's file comes back
    g = installed_game(L"ubat2"), bin = g + L"\\SporebinEP1";
    CHECK(CopyFileW(g_ubat.c_str(), (bin + L"\\uninstall.bat").c_str(), FALSE));
    CHECK(run_bat(bin, L"uninstall.bat"));
    CHECK(get(bin + L"\\steam_api.dll") == "the game's steam api" && !exists(bin + L"\\steam_api_orig.dll"));
    CHECK(!exists(bin + L"\\mods\\coop.dll") && !exists(bin + L"\\mods\\sporecoop.version"));
    // 3. the setup next to it (from the zip) does the work
    g = installed_game(L"ubat3"), bin = g + L"\\SporebinEP1";
    CHECK(CopyFileW(g_ubat.c_str(), (bin + L"\\uninstall.bat").c_str(), FALSE));
    CHECK(CopyFileW(setup_exe().c_str(), (bin + L"\\SporeCoopSetup.exe").c_str(), FALSE));
    DeleteFileW((bin + L"\\steam_api.dll").c_str());
    CHECK(run_bat(bin, L"uninstall.bat"));
    printf("  3. with the setup: steam_api.dll='%s' coop.dll %s, log: %s\n", get(bin + L"\\steam_api.dll").c_str(),
           exists(bin + L"\\mods\\coop.dll") ? "left" : "removed", get(bin + L"\\mods\\sporecoop-uninstall.log").c_str());
    CHECK(get(bin + L"\\steam_api.dll") == "the game's steam api");
    CHECK(!exists(bin + L"\\mods\\coop.dll") && !exists(bin + L"\\sporekit.dll"));
    CHECK(get(bin + L"\\mods\\sporekit\\symbols\\mine.sym") == "the player's own");
}

// Bundled CompatHub default mod (sporecoop.compathub): strict pack allowlist, nested apply_pack
// + cleanup_old, and uninstall preservation of sibling user mods.
static void test_bundled_compathub()
{
    printf("compathub: pack allowlist, nested apply_pack/cleanup_old, and uninstall preservation\n");

    // 1. upd::allowed_path strictly allows only the two exact bundled CompatHub paths under coop_mods/
    CHECK(upd::allowed_path("SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll"));
    CHECK(upd::allowed_path("SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json"));
    for (const char* bad : {
             "SporebinEP1/mods/coop_mods/evil/x.dll",
             "SporebinEP1/mods/COOP_MODS/evil/x.dll",
             "SporebinEP1/mods/coop_mods/sporecoop.compathub/../evil.dll",
             "SporebinEP1/mods/coop_mods/sporecoop.compathub/extra.dll",
             "SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll.new",
             "SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll.sporecoop-old",
             "SporebinEP1/mods/coop_mods/x.dll",
             "SporebinEP1/mods/coop_mods",
         }) {
        CHECK(!upd::allowed_path(bad));
    }
    {
        upd::Pack ok_pack;
        ok_pack.version = "0.9.0";
        ok_pack.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll", 0, bytes("CH_BIN")});
        ok_pack.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json", 0, bytes("{}")});
        upd::Pack parsed;
        std::string perr;
        CHECK(upd::parse_pack(upd::write_pack(ok_pack), parsed, perr) && parsed.files.size() == 2);

        upd::Pack bad_pack = ok_pack;
        bad_pack.files.push_back({"SporebinEP1/mods/coop_mods/evil/x.dll", 0, bytes("EVIL")});
        CHECK(!upd::parse_pack(upd::write_pack(bad_pack), parsed, perr));
    }

    // 2. apply_pack creates nested mods\coop_mods\sporecoop.compathub and cleanup_old deletes .sporecoop-old
    std::wstring g = fake_game(L"ch_pack");
    std::wstring bin = g + L"\\SporebinEP1";
    std::wstring ch_dir = bin + L"\\mods\\coop_mods\\sporecoop.compathub";
    std::wstring user_dir = bin + L"\\mods\\coop_mods\\user.custom";
    upd::Pack p1 = make_pack("0.9.0");
    p1.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll", 0, bytes("CH_DLL_1")});
    p1.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json", 0, bytes("CH_JSON_1")});
    std::string err;
    CHECK(upd::apply_pack(g, p1, err));
    CHECK(get(ch_dir + L"\\compathub.dll") == "CH_DLL_1");
    CHECK(get(ch_dir + L"\\mod.json") == "CH_JSON_1");

    upd::Pack p2 = make_pack("0.9.1");
    p2.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll", 0, bytes("CH_DLL_2")});
    p2.files.push_back({"SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json", 0, bytes("CH_JSON_2")});
    CHECK(upd::apply_pack(g, p2, err));
    CHECK(get(ch_dir + L"\\compathub.dll") == "CH_DLL_2");
    CHECK(get(ch_dir + L"\\mod.json") == "CH_JSON_2");
    if (upd::g_old_suffix_fix) {
        CHECK(get(ch_dir + L"\\compathub.dll.sporecoop-old") == "CH_DLL_1");
        CHECK(get(ch_dir + L"\\mod.json.sporecoop-old") == "CH_JSON_1");
    }
    put(user_dir + L"\\mod.json", "USER_MOD_MANIFEST");
    put(user_dir + L"\\keep.sporecoop-old", "USER_OLD_FILE");
    put(ch_dir + L"\\manual.old", "MANUAL_OLD");
    upd::cleanup_old(g);
    CHECK(!exists(ch_dir + L"\\compathub.dll.sporecoop-old") || !upd::g_old_suffix_fix);
    CHECK(!exists(ch_dir + L"\\mod.json.sporecoop-old") || !upd::g_old_suffix_fix);
    CHECK(get(ch_dir + L"\\manual.old") == "MANUAL_OLD" || !upd::g_old_suffix_fix);
    CHECK(get(user_dir + L"\\mod.json") == "USER_MOD_MANIFEST");
    CHECK(get(user_dir + L"\\keep.sporecoop-old") == "USER_OLD_FILE");

    // 3. inst::do_uninstall deletes sporecoop.compathub + staging/backups and preserves sibling user.custom
    DeleteFileW((ch_dir + L"\\manual.old").c_str());
    put(ch_dir + L"\\compathub.dll.new", "STALE_NEW");
    put(ch_dir + L"\\mod.json.sporecoop-tmp", "STALE_TMP");
    put(ch_dir + L"\\compathub.dll.sporecoop-old", "STALE_OLD");
    put(ch_dir + L"\\mod.json.sporecoop-old", "STALE_OLD_JSON");
    std::string msg;
    CHECK(inst::do_uninstall(g, msg));
    CHECK(!exists(ch_dir + L"\\compathub.dll"));
    CHECK(!exists(ch_dir + L"\\mod.json"));
    CHECK(!exists(ch_dir + L"\\compathub.dll.new"));
    CHECK(!exists(ch_dir + L"\\mod.json.sporecoop-tmp"));
    CHECK(!exists(ch_dir + L"\\compathub.dll.sporecoop-old"));
    CHECK(!exists(ch_dir + L"\\mod.json.sporecoop-old"));
    CHECK(!exists(ch_dir));
    CHECK(exists(bin + L"\\mods\\coop_mods"));
    CHECK(get(user_dir + L"\\mod.json") == "USER_MOD_MANIFEST");
    CHECK(!inst::has_sporecoop(g));

    // 4. inst::do_uninstall removes empty mods\coop_mods when no other user mods exist, and
    //    inst::has_sporecoop detects a half-removed install with only CompatHub left.
    std::wstring g2 = fake_game(L"ch_empty");
    std::wstring bin2 = g2 + L"\\SporebinEP1";
    std::wstring ch_dir2 = bin2 + L"\\mods\\coop_mods\\sporecoop.compathub";
    CHECK(upd::apply_pack(g2, p2, err));
    CHECK(inst::do_uninstall(g2, msg));
    CHECK(!exists(ch_dir2));
    CHECK(!exists(bin2 + L"\\mods\\coop_mods"));
    put(ch_dir2 + L"\\compathub.dll", "LEFTOVER_CH");
    CHECK(inst::has_sporecoop(g2) || !inst::g_uninstall_fix);

    // 5. install.bat and uninstall.bat handle bundled sporecoop.compathub while preserving user.custom
    if (!g_bat.empty() && !g_ubat.empty()) {
        std::wstring g3 = fake_game(L"ch_bat");
        std::wstring bin3 = g3 + L"\\SporebinEP1";
        std::wstring sc3 = bin3 + L"\\SporeCoop";
        std::wstring ch_dir3 = bin3 + L"\\mods\\coop_mods\\sporecoop.compathub";
        std::wstring user_dir3 = bin3 + L"\\mods\\coop_mods\\user.custom";
        stage_zip(bin3, "9");
        put(sc3 + L"\\mods\\coop_mods\\sporecoop.compathub\\compathub.dll", "BAT_CH_DLL");
        put(sc3 + L"\\mods\\coop_mods\\sporecoop.compathub\\mod.json", "BAT_CH_JSON");
        CHECK(run_bat_code(bin3) == 0);
        CHECK(get(ch_dir3 + L"\\compathub.dll") == "BAT_CH_DLL");
        CHECK(get(ch_dir3 + L"\\mod.json") == "BAT_CH_JSON");

        put(user_dir3 + L"\\mod.json", "USER_BAT_MOD");
        put(ch_dir3 + L"\\compathub.dll.sporecoop-old", "BAT_OLD");
        put(ch_dir3 + L"\\mod.json.new", "BAT_NEW");
        CHECK(CopyFileW(g_ubat.c_str(), (bin3 + L"\\uninstall.bat").c_str(), FALSE));
        CHECK(run_bat(bin3, L"uninstall.bat"));
        CHECK(!exists(ch_dir3));
        CHECK(get(user_dir3 + L"\\mod.json") == "USER_BAT_MOD");
    }
}

// Loader / non-ASCII + space path safety: sc_apply_pending (loader.c) in a Cyrillic + spaces folder,
// path traversal rejection (.., drive letters, absolute roots), slotfs in a Cyrillic + spaces folder,
// and loader PE marker check next to win_tests.exe (if present).
static void test_loader_cyrillic_spaces_and_security()
{
    printf("loader: Cyrillic + spaces path pending swap, traversal guard & slotfs\n");
    std::wstring g = fresh_dir(L"Spore \u0422\u0435\u0441\u0442 Folder");
    std::wstring pkg = g + L"\\Data\\SporeCoop.package";
    std::wstring list = g + L"\\SporebinEP1\\mods\\sporecoop.pending";
    std::wstring outside = g_tmp + L"\\escaped.txt";
    put(outside, "KEEP_OUTSIDE");
    put(outside + L".new", "EVIL");
    put(pkg, "OLD_PKG");
    put(pkg + L".new", "NEW_PKG");
    put(list, "..\\escaped.txt\nC:\\Windows\\evil.dll\n/abs/evil.dll\nData/SporeCoop.package\n");
    int left = sc_apply_pending(g.c_str(), 1);
    CHECK(left == 0);
    CHECK(get(pkg) == "NEW_PKG");
    CHECK(!exists(pkg + L".new"));
    CHECK(!exists(pkg + L".sporecoop-old"));
    CHECK(!exists(list));
    CHECK(get(outside) == "KEEP_OUTSIDE"); // traversal entries rejected

    // slotfs write into a folder with spaces + Cyrillic
    CreateDirectoryW((g + L"\\Games").c_str(), nullptr);
    std::wstring slot = g + L"\\Games\\Game1";
    std::string err;
    CHECK(wr(slot, world("Планета", "DATA123"), "Alice", "Планета", 0xABCDu, err));
    CHECK(exists(slot + L"\\stars.db"));

    // Verify steam_api.dll next to win_tests.exe (when built in build/) carries the loader marker line
    wchar_t exe[MAX_PATH];
    DWORD n = GetModuleFileNameW(nullptr, exe, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring dir(exe, n);
        size_t sl = dir.find_last_of(L"\\/");
        if (sl != std::wstring::npos) {
            std::wstring loader_dll = dir.substr(0, sl + 1) + L"steam_api.dll";
            if (exists(loader_dll)) {
                std::string raw = get_all(loader_dll);
                CHECK(raw.find("\r\nsporekit-loader (SporeCoop)\r\n") != std::string::npos);
            }
        }
    }
}

struct StackGuaranteeResult {
    BOOL q0 = FALSE;
    BOOL set_ok = FALSE;
    BOOL q1 = FALSE;
    BOOL q2 = FALSE;
    ULONG before = 0;
    ULONG prev_on_set = 0;
    ULONG actual = 0;
    ULONG actual2 = 0;
};

static DWORD WINAPI stack_guarantee_worker(void* arg)
{
    auto* r = (StackGuaranteeResult*)arg;
    r->q0 = SetThreadStackGuarantee(&r->before);
    ULONG req = 16u * 1024u;
    r->set_ok = SetThreadStackGuarantee(&req);
    r->prev_on_set = req;
    r->q1 = SetThreadStackGuarantee(&r->actual);
    r->q2 = SetThreadStackGuarantee(&r->actual2);
    return 0;
}

static int clamp_stack_guarantee_kb(int v)
{
    if (v < 0)
        return 0;
    if (v > 64)
        return 64;
    return v;
}

// Native Windows coverage (BUG-2010 / BUG-0246):
// (a) SetThreadStackGuarantee query + 16 KB apply + 0..64 KB config clamp behavior on Windows,
// (b) non-ASCII / Cyrillic + space directory path handling in slotfs and inifile (UTF-8 <-> UTF-16 roundtrip).
static void test_native_win_stack_and_unicode_paths()
{
    printf("win: SetThreadStackGuarantee 16 KB clamp & Cyrillic/space slotfs/inifile UTF-8<->UTF-16 roundtrip\n");

    // (a) Clamp and INI config roundtrip + real Win32 SetThreadStackGuarantee behavior on a worker thread
    std::wstring dir = fresh_dir(L"\u0418\u0433\u0440\u044b Spore \u041f\u0440\u043e\u0432\u0435\u0440\u043a\u0430");
    std::wstring ini_dir = dir + L"\\mods \u043f\u0430\u043f\u043a\u0430";
    CreateDirectoryW(ini_dir.c_str(), nullptr);
    std::wstring ini = ini_dir + L"\\sporekit.ini";

    CHECK(clamp_stack_guarantee_kb(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 16)) == 16);
    CHECK(skini::write_str(ini, "sporekit", "stack_guarantee_kb", "-8"));
    CHECK(clamp_stack_guarantee_kb(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 16)) == 0);
    CHECK(skini::write_str(ini, "sporekit", "stack_guarantee_kb", "0"));
    CHECK(clamp_stack_guarantee_kb(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 16)) == 0);
    CHECK(skini::write_str(ini, "sporekit", "stack_guarantee_kb", "16"));
    CHECK(clamp_stack_guarantee_kb(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 16)) == 16);
    CHECK(skini::write_str(ini, "sporekit", "stack_guarantee_kb", "128"));
    CHECK(clamp_stack_guarantee_kb(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 16)) == 64);

    StackGuaranteeResult sr;
    HANDLE th = CreateThread(nullptr, 0, stack_guarantee_worker, &sr, 0, nullptr);
    CHECK(th != nullptr);
    if (th) {
        CHECK(WaitForSingleObject(th, 5000) == WAIT_OBJECT_0);
        CloseHandle(th);
    }
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    bool is_wine = ntdll && GetProcAddress(ntdll, "wine_get_version") != nullptr;
    printf("  SetThreadStackGuarantee (%s): q0=%d before=%lu set_ok=%d prev=%lu q1=%d actual=%lu q2=%d actual2=%lu\n",
           is_wine ? "wine" : "windows", (int)sr.q0, (unsigned long)sr.before, (int)sr.set_ok,
           (unsigned long)sr.prev_on_set, (int)sr.q1, (unsigned long)sr.actual, (int)sr.q2,
           (unsigned long)sr.actual2);
    if (!is_wine) {
        ULONG lo = sr.before > 16u * 1024u ? sr.before : 16u * 1024u;
        ULONG hi = sr.before > 64u * 1024u ? sr.before : 64u * 1024u;
        CHECK(sr.q0 != FALSE && sr.set_ok != FALSE && sr.q1 != FALSE && sr.q2 != FALSE);
        CHECK(sr.actual >= lo && sr.actual <= hi);
        CHECK(sr.actual2 == sr.actual);
    } else if (sr.set_ok && sr.q1 && sr.actual > 0) {
        CHECK(sr.actual >= 16u * 1024u);
        if (sr.q2)
            CHECK(sr.actual2 == sr.actual);
    }

    // (b) Non-ASCII / Cyrillic + space directory path handling in inifile and slotfs (UTF-8 <-> UTF-16 roundtrip)
    std::string dir_u8 = slotfs::narrow(dir);
    CHECK(!dir_u8.empty());
    CHECK(slotfs::widen(dir_u8) == dir);
    std::wstring deep_sample = dir + L"\\\u041f\u0430\u043f\u043a\u0430 \u0416\u0438\u0437\u043d\u044c\\J\u00f6rg \u592a\u90ce.spo";
    CHECK(slotfs::widen(slotfs::narrow(deep_sample)) == deep_sample);

    const char* host_u8 = "\xD0\x98\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA \xD0\x9E\xD0\xB4\xD0\xB8\xD0\xBD"; // "Игрок Один"
    const char* planet_u8 = "\xD0\x97\xD0\xB5\xD0\xBC\xD0\xBB\xD1\x8F \xD0\x9D\xD0\xBE\xD0\xB2\xD0\xB0\xD1\x8F"; // "Земля Новая"
    std::string planet_spo_u8 = std::string(planet_u8) + ".spo";

    CHECK(skini::write_str(ini, "coop", "name", host_u8));
    CHECK(skini::read_str(ini, "coop", "name", "") == host_u8);
    CHECK(skini::read_int(ini, "sporekit", "stack_guarantee_kb", 0) == 128);

    std::wstring games = dir + L"\\Games";
    CreateDirectoryW(games.c_str(), nullptr);
    std::string err, note;
    std::wstring slot = slotfs::pick(games, L"", host_u8, planet_u8, planet_spo_u8, true, note);
    CHECK(!slot.empty());
    CHECK(slotfs::widen(slotfs::narrow(slot)) == slot);

    auto w = world(planet_u8, "CYRILLIC_PAYLOAD_1");
    w.push_back({"sub/\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB5 1.pkp", {'O', 'K', '1'}});
    CHECK(wr(slot, w, host_u8, planet_u8, 0x2010u, err));
    CHECK(exists(slot + L"\\sporecoop.txt"));
    CHECK(exists(slot + L"\\" + slotfs::widen(planet_spo_u8)));

    slotfs::Marker m = slotfs::marker(slot);
    CHECK(m.coop && m.host == host_u8 && m.planet == planet_u8);

    std::vector<slotfs::File> collected;
    err.clear();
    CHECK(slotfs::collect(slot, collected, err));
    CHECK(collected.size() == 4);
    bool got_spo = false, got_sub_cyr = false;
    for (const auto& f : collected) {
        if (f.rel == planet_spo_u8 && std::string(f.data.begin(), f.data.end()) == "CYRILLIC_PAYLOAD_1")
            got_spo = true;
        if (f.rel == "sub/\xD0\xB4\xD0\xB0\xD0\xBD\xD0\xBD\xD1\x8B\xD0\xB5 1.pkp" &&
            std::string(f.data.begin(), f.data.end()) == "OK1")
            got_sub_cyr = true;
    }
    CHECK(got_spo && got_sub_cyr);

    std::wstring slot_again = slotfs::pick(games, L"", host_u8, planet_u8, planet_spo_u8, true, note);
    CHECK(lower(slot_again) == lower(slot));
}

// BUG-2192: borderless apply/restore on a real disposable Win32 window, including normal toggle,
// transient placement capture failure + retry, and failed placement restore fallback.
static void test_borderless_disposable_window_bug2192()
{
    printf("display: borderless placement capture/recovery on a disposable Win32 window (BUG-2192)\n");
    HWND w = CreateWindowExW(WS_EX_WINDOWEDGE, L"STATIC", L"SporeCoopBorderlessTest", WS_OVERLAPPEDWINDOW,
                             40, 50, 800, 600, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    CHECK(w != nullptr);
    if (!w)
        return;

    auto read_rect = [](HWND hw) -> skdisp::RectI {
        RECT r{};
        if (!GetWindowRect(hw, &r))
            return {};
        return {(int32_t)r.left, (int32_t)r.top, (int32_t)r.right, (int32_t)r.bottom};
    };
    auto read_mon_rect = [](HWND hw, skdisp::RectI& out) -> bool {
        HMONITOR m = MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST);
        MONITORINFO mi{};
        mi.cbSize = sizeof mi;
        if (!m || !GetMonitorInfoW(m, &mi))
            return false;
        out = {(int32_t)mi.rcMonitor.left, (int32_t)mi.rcMonitor.top, (int32_t)mi.rcMonitor.right,
               (int32_t)mi.rcMonitor.bottom};
        return out.valid();
    };

    const uint32_t orig_style = (uint32_t)GetWindowLongW(w, GWL_STYLE);
    const skdisp::RectI orig_rect = read_rect(w);
    const HMONITOR orig_mon = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
    skdisp::RectI mon_rect{};
    CHECK(orig_rect.valid() && read_mon_rect(w, mon_rect) && skdisp::has_window_borders(orig_style));

    struct DisposableOps {
        HWND w;
        WINDOWPLACEMENT& wp;
        bool fail_capture = false;
        bool fail_restore_wp = false;
        bool fail_restore_rect = false;
        uint32_t get_style() const { return (uint32_t)GetWindowLongW(w, GWL_STYLE); }
        uint32_t get_exstyle() const { return (uint32_t)GetWindowLongW(w, GWL_EXSTYLE); }
        bool get_rect(skdisp::RectI& out) const
        {
            RECT r{};
            if (!GetWindowRect(w, &r))
                return false;
            out = {(int32_t)r.left, (int32_t)r.top, (int32_t)r.right, (int32_t)r.bottom};
            return out.valid();
        }
        bool get_monitor_rect(skdisp::RectI& out) const
        {
            HMONITOR m = MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{};
            mi.cbSize = sizeof mi;
            if (!m || !GetMonitorInfoW(m, &mi))
                return false;
            out = {(int32_t)mi.rcMonitor.left, (int32_t)mi.rcMonitor.top, (int32_t)mi.rcMonitor.right,
                   (int32_t)mi.rcMonitor.bottom};
            return out.valid();
        }
        bool capture_placement() const
        {
            if (fail_capture)
                return false;
            wp = {};
            wp.length = sizeof wp;
            return GetWindowPlacement(w, &wp) != FALSE;
        }
        void set_style(uint32_t s) const { SetWindowLongW(w, GWL_STYLE, (LONG)s); }
        void set_exstyle(uint32_t ex) const { SetWindowLongW(w, GWL_EXSTYLE, (LONG)ex); }
        bool apply_pos(const skdisp::RectI& mon) const
        {
            return SetWindowPos(w, HWND_TOP, mon.left, mon.top, mon.width(), mon.height(),
                                SWP_FRAMECHANGED | SWP_NOOWNERZORDER | SWP_NOACTIVATE) != FALSE;
        }
        bool restore_placement() const
        {
            if (fail_restore_wp)
                return false;
            return SetWindowPlacement(w, &wp) != FALSE;
        }
        bool restore_rect(const skdisp::RectI& r) const
        {
            if (fail_restore_rect)
                return false;
            return SetWindowPos(w, nullptr, r.left, r.top, r.width(), r.height(),
                                SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
        }
        bool apply_frame_changed() const
        {
            return SetWindowPos(w, nullptr, 0, 0, 0, 0,
                                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) != FALSE;
        }
    };

    WINDOWPLACEMENT wp{};
    skdisp::BorderlessState st{};
    DisposableOps ops{w, wp};

    // 1) Normal toggle ON -> OFF.
    st.enabled = true;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::Applied);
    CHECK(st.applied && !skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == mon_rect);
    st.enabled = false;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::RestoredPlacement);
    CHECK(!st.applied && skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == orig_rect && MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) == orig_mon);

    // 2) Fail first placement capture -> defer without mutation -> retry succeeds -> turn OFF restores.
    st = {};
    st.enabled = true;
    ops.fail_capture = true;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::DeferredCaptureFailed);
    CHECK(!st.applied && skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == orig_rect);
    ops.fail_capture = false;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::Applied);
    CHECK(st.applied && !skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == mon_rect);
    st.enabled = false;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::RestoredPlacement);
    CHECK(!st.applied && skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == orig_rect && MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) == orig_mon);

    // 3) Failed recovery on Restore: both fail -> stays retryable; fallback rect succeeds -> restores style & rect.
    st = {};
    st.enabled = true;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::Applied);
    st.enabled = false;
    ops.fail_restore_wp = true;
    ops.fail_restore_rect = true;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::RestoreFailed);
    CHECK(st.applied && st.can_restore());
    ops.fail_restore_rect = false;
    CHECK(skdisp::step_borderless(st, true, ops) == skdisp::BorderlessStepResult::RestoredFallbackRect);
    CHECK(!st.applied && skdisp::has_window_borders((uint32_t)GetWindowLongW(w, GWL_STYLE)));
    CHECK(read_rect(w) == orig_rect && MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST) == orig_mon);

    DestroyWindow(w);
}

int main(int argc, char** argv)
{
    for (int i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--old"))
            g_old = true;
        else if (!strcmp(argv[i], "--old-suffix")) // BUG-0114 alone (update.old_suffix)
            upd::g_old_suffix_fix = false;
        else if (!strcmp(argv[i], "--old-keep")) // BUG-0150 alone (update.keep_failed)
            upd::g_keep_failed_fix = false;
        else if (!strcmp(argv[i], "--old-iniencode")) // only this switch off (BUG-0245)
            skini::g_encode_fix = false;
        else if (!strcmp(argv[i], "--old-inilock"))
            skini::g_lock_fix = false;
        else if (!strcmp(argv[i], "--old-paths")) // BUG-0242
            upd::g_path_fix = false;
        else if (!strcmp(argv[i], "--old-lock")) // BUG-0243
            upd::g_lock_fix = false;
        else if (!strcmp(argv[i], "--old-ga")) // BUG-0391 (setup only)
            inst::g_ga_fix = false;
        else if (!strcmp(argv[i], "--old-gadir")) // BUG-0391, the Steam GA folder (setup only)
            inst::g_ga_dir_fix = false;
        else if (!strcmp(argv[i], "--steam") && i + 1 < argc)
            g_steam = upd::widen(argv[++i]);
        else if (!strcmp(argv[i], "--old-web")) // BUG-0392 (update.web_fallback)
            upd::g_web_fallback_fix = false;
        else if (!strcmp(argv[i], "--old-retry")) // BUG-0755 (update.retry)
            upd::g_retry_fix = false;
        else if (!strcmp(argv[i], "--old-pending")) // BUG-1019 (update.pending_whole)
            upd::g_pending_whole_fix = false;
        else if (!strcmp(argv[i], "--old-move")) // BUG-0848 (world.staged_move)
            slotfs::g_staged_move_fix = false;
        else if (!strcmp(argv[i], "--old-own")) // BUG-1434 (world.copy_own_save)
            slotfs::g_own_fix = false;
        else if (!strcmp(argv[i], "--old-collect")) // BUG-0847 (world.share_complete)
            slotfs::g_collect_fix = false;
        else if (!strcmp(argv[i], "--old-closewait")) // BUG-0853 (the test's own race)
            g_close_wait_fix = false;
        else if (!strcmp(argv[i], "--old-uninstall")) // BUG-0851 (setup only)
            inst::g_uninstall_fix = false;
        else if (!strcmp(argv[i], "--old-verpick")) // BUG-1545 (setup only)
            inst::g_version_pick_fix = false;
        else if (!strcmp(argv[i], "--ubat") && i + 1 < argc)
            g_ubat = upd::widen(argv[++i]);
        else if (!strcmp(argv[i], "--setup") && i + 1 < argc)
            g_setup = upd::widen(argv[++i]);
        else if (!strcmp(argv[i], "--bat") && i + 1 < argc)
            g_bat = upd::widen(argv[++i]);
        else if (!strcmp(argv[i], "--exclude") && i + 1 < argc)
            g_excl = upd::widen(argv[++i]);
    }
    if (g_old) {
        inst::g_fix = false;
        upd::g_old_suffix_fix = upd::g_keep_failed_fix = false;
        upd::g_dup_fix = false;
        slotfs::g_busy_fix = slotfs::g_match_fix = slotfs::g_write_fix = false;
        slotfs::g_fallback_fix = slotfs::g_cleanup_fix = false;
        slotfs::g_staged_move_fix = slotfs::g_collect_fix = false;
        slotfs::g_own_fix = false;
        skini::g_unicode_fix = false;
        skini::g_encode_fix = skini::g_lock_fix = false;
        upd::g_path_fix = false;
        upd::g_lock_fix = false;
        inst::g_ga_fix = inst::g_ga_dir_fix = false;
        inst::g_uninstall_fix = false;
        inst::g_version_pick_fix = false;
        g_close_wait_fix = false;
        upd::g_web_fallback_fix = false;
        upd::g_retry_fix = false;
        upd::g_pending_whole_fix = false;
    }
    upd::g_retry_unit_ms = 50; // the in-process retries wait 50 / 150 ms (the setup's real 1 s / 3 s)
    upd::g_log = [](const std::string& s) { printf("    log: %s\n", s.c_str()); };
    wchar_t t[MAX_PATH];
    GetTempPathW(MAX_PATH, t);
    g_tmp = std::wstring(t) + L"sporecoop-win-tests";
    rmtree(g_tmp);
    CreateDirectoryW(g_tmp.c_str(), nullptr);
    test_slot_alias();
    if (argc == 2 && !strcmp(argv[1], "--slot-alias"))
        return g_fail ? 1 : 0;
    test_cleanup_old();
    test_apply_pack();
    test_apply_rollback();
    test_update_lock();
    test_pending();
    test_pending_long();
    test_apply_pack_prunes_stale_pending();
    test_slot_busy();
    test_slot_match();
    test_slot_write_fails();
    test_slot_fallback();
    test_slot_own_progress();
    test_slot_leftovers();
    test_staged_move();
    test_share_collect();
    test_ini_unicode();
    test_ini_encoding();
    test_setup_packs();
    test_setup_close();
    test_install_bat();
    test_install_bat_backup();
    test_uninstall();
    test_uninstall_bat();
    test_bundled_compathub();
    test_ga_folder();
    test_setup_ga_window();
    test_steam_ga_folder();
    test_setup_steam_ga();
    test_real_steam();
    test_web_fallback();
    test_setup_api403();
    test_retry();
    test_setup_retry();
    test_version_picker();
    test_atom_unverified_default();
    test_offline_version_pack_selection();
    test_setup_explicit_version_gui();
    test_downgrade_confirmation_binding();
    test_loader_cyrillic_spaces_and_security();
    test_native_win_stack_and_unicode_paths();
    test_borderless_disposable_window_bug2192();
    rmtree(g_tmp);
    printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
