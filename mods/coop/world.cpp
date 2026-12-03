// World sharing: the host streams its current save folder (AppData\Spore\Games\GameN)
// to a joining guest, who stores it as a new save slot. See docs/03-gameplay.md 3.2.
#include "world.h"
#include "lifecycle.h"

#include <winsock2.h>
#define WIN32_LEAN_AND_MEAN
#include <shlobj.h>
#include <windows.h>

#include <cstdio>
#include <algorithm>
#include <deque>
#include <map>
#include <set>

#include "game.h"
#include "autosave.h"
#include "founders.h"
#include "creations.h"
#include "civ.h"
#include "cellsync.h"
#include "sporekit_game.hpp"
#include "modes.h"
#include "stage_epoch.h"
#include "mouse.h"
#include "coop_ui.h"
#include "slotfs.h"
#include "world_path.h"
#include "net/fixes.h"
#include "net/utf8.h"
#include "sui.h"
#include "fixes.h"
#include "savestrip.h"
#include "spacecoop.h"
#include "parties_net.h"
#include "galaxy_menu.h"

namespace world {

static const SkHost* H;
static SkMod* M;
static std::function<void(const std::string&)> g_feed;
static AutosaveClock g_autosave;
static bool g_autosave_enabled;
static bool g_autosave_show_confirmation;
static uint32_t g_autosave_world;
static uint64_t g_autosave_posted, g_autosave_retry, g_autosave_before;
static std::wstring g_autosave_slot;
// BUG-9304: the posted autosave is Spore's silent save (confirmed by its write, it has no box); a silent autosave that
// wrote nothing in 30 s makes this world's next ones the pause-menu save again; the silent write's 4 s (save_busy)
static bool g_autosave_silent, g_silent_autosave_failed;
static uint64_t g_silent_at;
static unsigned g_silent_autosaves, g_silent_autosaves_confirmed, g_silent_autosave_fallbacks; // tests (BUG-9304)

static void autosave_world(uint32_t world)
{
    if (world == g_autosave_world) return;
    g_autosave_world = world;
    g_autosave = {};
    g_autosave_posted = g_autosave_retry = g_autosave_before = 0;
    g_autosave_show_confirmation = false;
    g_autosave_slot.clear();
    g_autosave_silent = g_silent_autosave_failed = false;
}

void request_autosave()
{
    if (!g_autosave_enabled) return;
    const auto world = modes::current_world();
    if (!world) return;
    autosave_world(world);
    g_autosave.event_pending = true;
    // Give an existing milestone share time to post its own native save first.
    g_autosave_retry = GetTickCount64() + 3000;
}
struct CheckpointReload {
    std::wstring slot;
    std::string planet, key;
    uint64_t requested = 0, previous_write = 0, latest_write = 0, stable_since = 0;
};
static CheckpointReload g_checkpoint_reload;

using File = slotfs::File;

struct ResumeWorld {
    uint64_t receipt = 0;
    std::wstring slot;
    uint32_t world = 0, epoch = 0;
    uint64_t write = 0;
    int food = 0;
};
static std::deque<ResumeWorld> g_sent_resume;
static ResumeWorld g_guest_resume, g_wait_resume;
static uint64_t g_wait_resume_until;
static bool g_resume_world = true;

struct Out {
    uint8_t peer;
    std::vector<File> files;
    uint32_t world_id = 0;
    uint64_t receipt = 0;
    std::string planet;
    size_t fi = 0, off = 0;
    bool header_sent = false;
    bool done = false;
    uint64_t t0 = GetTickCount64(); // support log: how long the transfer took
    net::Session::Link l0;          // the link's counters at the offer (BUG-0405: resends of the transfer)
};

// BUG-0405: a queued transfer is watched until the guest has acknowledged all of it, then one log
// line says how many packets it took and how many of them were resends
struct Drain {
    uint8_t peer;
    uint64_t t0;
    size_t kb;
    net::Session::Link l0;
};
static std::vector<Drain> g_drain;

struct In {
    bool active = false;
    net::WorldOffer offer;
    std::map<uint16_t, File> files;
    uint32_t received = 0;
    uint64_t t0 = GetTickCount64(); // support log: the offer arrived (In{} is made at each offer)
};

// A received world comes from another player's machine: only plain relative names inside the
// save slot, sane sizes (a save slot is a few MB; a Space save with many systems stays far below)
using slotfs::kMaxWorldBytes; // (slotfs.h: 128 MB, 2048 files; the host's collect checks them too, BUG-0847)
using slotfs::kMaxWorldFiles;

// BUG-0785: the names Windows opens as devices (con, nul, com1, lpt1.spo ...) are refused too: CreateFileW opened
// the device instead of a file of the slot, the write went nowhere (or waited on a serial port) and the world counted
// as written without that file. `coop.fix world.device_names off`: the check before (world_path.h).
static bool g_device_names_fix = true;
COOP_FIX("world.device_names", "BUG-0785", g_device_names_fix, "world: a received file named as a Windows device (con, nul, com1, lpt1.spo) is refused");
static bool safe_rel(const std::string& rel) { return world_path::safe_rel(rel, g_device_names_fix); }

static std::deque<Out> g_out;
static std::function<void(uint8_t, const std::vector<const std::vector<uint8_t>*>&)> g_share_hook;
void set_share_hook(std::function<void(uint8_t, const std::vector<const std::vector<uint8_t>*>&)> f) { g_share_hook = std::move(f); }
static bool g_auto_load = true;
static In g_in;

static std::wstring games_dir()
{
    wchar_t p[MAX_PATH];
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p))) // profile-aware (hooked)
        return {};
    return std::wstring(p) + L"\\Spore\\Games";
}

static std::string narrow(const std::wstring& w)
{
    int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, 0);
    WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}
static std::wstring widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

// newest Games\Game* folder = the slot the host played/saved last
static std::wstring newest_slot()
{
    std::wstring dir = games_dir(), best;
    FILETIME bt{};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\Game*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return {};
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        // the folder time does not change when files inside are rewritten: use lastSave.pld
        WIN32_FILE_ATTRIBUTE_DATA a;
        std::wstring p = dir + L"\\" + fd.cFileName;
        if (!GetFileAttributesExW((p + L"\\lastSave.pld").c_str(), GetFileExInfoStandard, &a))
            continue;
        if (best.empty() || CompareFileTime(&a.ftLastWriteTime, &bt) > 0) {
            best = p;
            bt = a.ftLastWriteTime;
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// tests (BUG-0301): the retry of a share save the game refused (on a planet), ms; 0 = every frame,
// so the save lands in the first frame the game allows it (the race of the lab, made certain)
static unsigned g_share_retry_ms = 2000;
static int c_worldfix(void*, int argc, const char* const* argv, SkOut* out);
// BUG-0357: a Space save is posted as a message and written frames later (1.1 s under load in the
// lab): the host's ship landed on a planet in between, the save was written there, and a guest that
// loaded it faulted every frame at 0xEBDD12 (a planet-made Space save, docs/07-modes.md 7.2). The
// context is read when the save really writes the world (savestrip's write watch); a share whose
// save was written on a planet saves again (save_game then waits until the ship is off the planet).
// Off: the share goes out with that save (0.7.3.1).
static bool g_planet_save_fix = true;
COOP_FIX("world.share_planet_save", "BUG-0357", g_planet_save_fix, "world: a Space share save that was written on a planet (the ship landed after it was posted) is made again off the planet");
static uint64_t g_planet_write_at; // tick count of the last world write of a save in Space on a planet
static unsigned g_planet_saves;    // tests: shares saved again because their save was written on a planet
// tests (coop.worldfix landsave <ms>): the ship lands <ms> after the next Space share save is posted
// (-1 off). A landing in the frame of the post makes the game drop that save (nothing written); in
// the lab the landing came 0.3 s after the post, when the game had taken the save but not written it.
static int g_land_after_ms = -1;
static uint64_t g_land_at;
static void save_write_watch()
{
    if (game::mode_id() != modes::kSpace)
        return;
    uintptr_t get = H->sym("Simulator::GetCurrentContext");
    if (get && skg::cdecl_call<int>(get) == 0)
        g_planet_write_at = GetTickCount64();
}

static void install_intro_hook();
static void install_save_hook(); // upstream BUG-1413
static void on_device_event(void*, int ev, void*); // upstream BUG-1537
// coop.menuslot <GameN> (tests, BUG-0676): the galaxy menu shows the planets of another save slot, as when the player
// picks that slot: the save database moves there and the star manager reads its stars (the menu rebuilds its planets
// on the message 0x625D27D that sends). Outside the frame (it rebuilds UI).
static int c_menuslot(void*, int argc, const char* const* argv, SkOut* out)
{
    if (argc < 2 || game::mode_id() != modes::kMenu) {
        H->out_printf(out, "usage: coop.menuslot <GameN> (in the galaxy menu)\n");
        return 1;
    }
    void* db = skg::cdecl_call<void*>(H->sym("Resource::GetDatabaseByID"), 0x4729A47u);
    uintptr_t starget = H->sym("Simulator::cStarManager::Get"), readstars = H->sym("Simulator::cStarManager::ReadStarsFromSaveDB");
    if (!db || !starget || !readstars) {
        H->out_printf(out, "no save database / star manager\n");
        return 1;
    }
    std::u16string dir;
    for (wchar_t c : games_dir() + L"\\" + widen(argv[1]) + L"\\")
        dir += (char16_t)(c == L'\\' ? L'/' : c);
    skg::vcall<bool>(db, 0x1C / 4); // Close
    bool set = skg::vcall<bool>(db, 0x2C / 4, dir.c_str()); // SetLocation
    bool open = set && skg::vcall<bool>(db, 0x18 / 4, 3, 6, 0); // Open(ReadWrite, CD::Default, autoOpen=false)
    if (open)
        if (void* sm = skg::cdecl_call<void*>(starget))
            skg::thiscall<void>(readstars, sm);
    H->out_printf(out, "galaxy menu: slot %s (SetLocation %d, Open %d)\n", argv[1], set, open);
    return open ? 0 : 1;
}

void init(const SkHost* host, SkMod* mod, std::function<void(const std::string&)> feed)
{
    H = host;
    M = mod;
    g_feed = std::move(feed);
    g_autosave_enabled = H->config_int(M, "coop", "autosave", 1) != 0;
    H->command_add(M, "coop.worldfix",
                   "coop.worldfix [<name> 0|1 | queue <id>... | failnext | retry <ms> | landsave <ms>|-1] - world sharing fix switches (tests: 0 = the old behaviour); "
                   "queue: shares for these players in one frame, each with a save",
                   c_worldfix, nullptr, SK_CMD_MAIN_THREAD);
    savestrip::set_write_watch(save_write_watch);
    H->command_add(M, "coop.menuslot", "coop.menuslot <GameN> - tests: the galaxy menu shows that save slot's planets (BUG-0676)",
                   c_menuslot, nullptr, SK_CMD_OUTSIDE_FRAME);
    install_intro_hook(); // BUG-0626
    install_save_hook();  // upstream BUG-1413 (BUG-9384)
    H->subscribe(M, SK_EV_DEVICE_LOST, on_device_event, nullptr);  // upstream BUG-1537 (BUG-9384)
    H->subscribe(M, SK_EV_DEVICE_RESET, on_device_event, nullptr); // upstream BUG-1537 (BUG-9384)
}

static std::wstring current_db_dir(bool lower = true);
static bool dir_has(const std::wstring& dir, const std::wstring& file);

// "<name>.spo" of a planet ("snapshot.spo" is the game's temporary file of an unsaved game)
static bool is_planet_file(const std::string& n)
{
    return n.size() > 4 && n.compare(n.size() - 4, 4, ".spo") == 0 && n != "snapshot.spo" &&
           n.find_first_of("/\\") == std::string::npos;
}

// The save slot to send and the planet in it. A slot (Games\GameN) is a galaxy: every game the
// player starts on a free disc of the galaxy menu is one more <planet>.spo in the same folder (a
// new Cell or Creature game next to an old one: Game0 holds both), so the folder does not tell which
// game is played; the planet does: CurrentGameName, set when a game is started or loaded.
//   1. the folder the save database points to (where the game writes this game's saves), if it holds
//      the planet's file; 2. else the newest copy of that file in any Games\GameN.
// No file of the played planet (not saved yet: a save request the game did not carry out): empty,
// `missing` set; the caller saves again. Another planet of the slot is never offered instead: the
// guest then loaded an old game of the host (bug report 2026-10-24: a planet named in Cyrillic was
// not found, the slot's other planet went out). Only from a menu (no game played, CurrentGameName
// "SaveGame") the newest slot and a planet in it are sent, as before.
static std::wstring current_slot(std::string& planet, bool& missing, const std::string& hint = "")
{
    planet = modes::current_world_name(); // "Name.spo", UTF-8
    missing = false;
    if (!is_planet_file(planet) && is_planet_file(hint))
        planet = hint; // (in a menu: the planet its caller played, not the save folder's first one)
    if (!is_planet_file(planet)) {
        planet.clear();
        return newest_slot();
    }
    std::wstring file = widen(planet), db = current_db_dir(false);
    if (!db.empty() && dir_has(db, file))
        return db;
    std::wstring dir = games_dir(), best;
    FILETIME bt{};
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\Game*").c_str(), &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                continue;
            std::wstring p = dir + L"\\" + fd.cFileName;
            WIN32_FILE_ATTRIBUTE_DATA a;
            if (!GetFileAttributesExW((p + L"\\" + file).c_str(), GetFileExInfoStandard, &a))
                continue;
            if (best.empty() || CompareFileTime(&a.ftLastWriteTime, &bt) > 0) {
                best = p;
                bt = a.ftLastWriteTime;
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    if (best.empty())
        missing = true;
    else
        H->log(M, SK_WARN, "world: %s is not in the save folder %s: sending the newest copy in %s", planet.c_str(),
               narrow(db).c_str(), narrow(best).c_str());
    return best;
}

// The game confirms every save with a native box "The game on planet <name> is saved." (UTFWin
// window, control id 0x06318E78, OK button; closed boxes stay in the tree without the visible
// flag). While it is up the simulation is paused (a cell does not move), and sometimes the box
// also holds the frames. It used to be confirmed with one Enter posted 2.5 s after our save: under
// CPU load the box came later, stayed open and the host's game stood still - its frames too, so
// the guest got no host state (no partner cell). Now the box is watched for after each save and
// confirmed once it is visible (UI reads outside the frame); the world is shared when it was seen.
constexpr uint32_t kSavedBoxId = 0x06318E78;
static uint64_t g_saved_at, g_box_watch_until, g_box_seen_at, g_box_next_check, g_box_last_enter;
static bool g_box_task;
// BUG-9057 / BUG-9101 (Lineages): merged into upstream's world.saved_box_only (BUG-0846) and
// world.saved_box_cursor (BUG-0804) below; the box is looked for every 50 ms while one is expected.
bool g_box_hold = false; // tests (BUG-0482): the saved box stays up until `coop.save confirm`

static sui::Win first_visible(sui::Win w, uint32_t id, int depth = 0)
{
    if (!w || depth > 12 || !sui::visible(w))
        return nullptr;
    if (sui::control_id(w) == id)
        return w;
    for (sui::Win c : sui::children(w))
        if (sui::Win f = first_visible(c, id, depth + 1))
            return f;
    return nullptr;
}

// BUG-0599: the co-op window (always in front for the mouse) over the box took the mod's click on the box's OK
// although the box is drawn above it: the box stayed and the host's game stayed paused while the window was open
// (coop_chat_pause.py, 2026-11-05). The window steps aside (hidden for 0.6 s) for the click. Off: the click hits
// the window (0.7.7).
static bool g_box_aside_fix = true;
COOP_FIX("world.box_aside", "BUG-0599", g_box_aside_fix, "world: the co-op window steps aside while the mod confirms the game saved box under it");

// the box's OK button (the check mark, control id 0xFFFFFFF1, 2026-10-23 tree dump)
constexpr uint32_t kSavedBoxOk = 0xFFFFFFF1;

// BUG-0846: 0x06318E78 is the game's message-box layout, not only the saved box: the pause menu's
// "Do you want to save your game?" (Don't Save 0x05107B17, Cancel 0x05107B19, Save 0x05107B1A, no OK;
// lab tree dump 2026-11-12) and the Civ captured-city specialty question (0x05107B19 / 0x05107B1A,
// from the fork) use it too. The watcher took the first one it saw for the saved box: it posted Enter
// on the question (the question was answered for the player) and counted the save as written, then
// stopped watching when the question closed, and the real saved box stayed up with the game paused
// (coop_saved_box.py --case question). Now a box counts only with its OK and none of the choice
// buttons, the watch goes on while a saved box is up, and no new save is posted under an old box.
// Off: any visible 0x06318E78 (0.7.12).
static bool g_saved_box_fix = true;
COOP_FIX("world.saved_box_only", "BUG-0846", g_saved_box_fix, "world: only the game saved box (its OK, no choice buttons) is confirmed and counts for a save, not the game's questions of the same window");
// BUG-0804: the click on the box's OK kept SporeKit's virtual cursor at the OK point for 5 s (the
// game read the mouse there: a Cell steered to it). Off: the 5 s (0.7.12).
static bool g_box_cursor_fix = true;
COOP_FIX("world.saved_box_cursor", "BUG-0804", g_box_cursor_fix, "world: the mod's click on the game saved box gives the mouse back to the player right after the click");
// BUG-0806: an OK button outside the game window (the box placed past the edge) was clicked every
// second for the whole watch and never hit; the click command still succeeded, so Enter never came.
// Now an OK outside the client area is confirmed with Enter (the box is the modal window then).
// Off: the useless click (0.7.12).
static bool g_box_offscreen_fix = true;
COOP_FIX("world.saved_box_offscreen", "BUG-0806", g_box_offscreen_fix, "world: a game saved box whose OK is outside the game window is confirmed with Enter");

static bool g_saved_box_visible; // the last look saw a saved box up (BUG-0846)
static unsigned g_box_questions; // tests: looks that found a question of the same window, left alone
static unsigned g_box_enters;    // tests: Enters posted for an OK outside the window (BUG-0806)

static void all_visible(sui::Win w, uint32_t id, std::vector<sui::Win>& out, int depth = 0)
{
    if (!w || depth > 12 || !sui::visible(w))
        return;
    if (sui::control_id(w) == id) {
        out.push_back(w);
        return;
    }
    for (sui::Win c : sui::children(w))
        all_visible(c, id, out, depth + 1);
}

static bool is_saved_box(sui::Win box)
{
    if (!first_visible(box, kSavedBoxOk))
        return false;
    for (uint32_t id = 0x05107B17; id <= 0x05107B1A; id++)
        if (first_visible(box, id))
            return false;
    return true;
}

static sui::Win find_saved_box()
{
    if (!g_saved_box_fix)
        return first_visible(sui::main_window(), kSavedBoxId);
    std::vector<sui::Win> boxes;
    all_visible(sui::main_window(), kSavedBoxId, boxes);
    for (sui::Win b : boxes)
        if (is_saved_box(b))
            return b;
    if (!boxes.empty() && !g_box_questions++)
        H->log(M, SK_INFO, "world: a question of the game (window 0x06318E78 without its OK) is up: not the saved box, left to the player");
    return nullptr;
}

static void box_task(void*)
{
    g_box_task = false;
    sui::Win box = find_saved_box();
    g_saved_box_visible = box != nullptr;
    if (!box) {
        if (g_box_seen_at) // confirmed and closed: stop watching (a later Enter hit other menus)
            g_box_watch_until = 0;
        return;
    }
    uint64_t now = GetTickCount64();
    if (g_saved_box_fix) g_box_watch_until = now + 30000;
    if (!g_box_seen_at)
        H->log(M, SK_INFO, "world: the game saved box is up %llu ms after the save: confirming it",
               (unsigned long long)(now - g_saved_at));
    g_box_seen_at = now;
    if (g_saved_box_fix) // watched while it is up (a box that outlives the 30 s is still confirmed)
        g_box_watch_until = std::max(g_box_watch_until, now + 5000);
    if (g_box_hold) {
        g_box_watch_until = now + 30000;
        return;
    }
    if (now - g_box_last_enter < 1000)
        return;
    g_box_last_enter = now;
    // Click its OK button: the box is in front of everything. An Enter went to the window with the
    // keyboard focus: with the pause menu open (a guest joining makes the host save) it pressed a
    // pause menu button and the host left the game to the main menu or quit Spore (chaos tests,
    // 2026-10-23: both 3-4 s after such an Enter).
    if (sui::Win ok = first_visible(box, kSavedBoxOk)) {
        sui::Rect r = sui::drawn_rect(ok); // BUG-9238: where it shows (the click is mapped back like the player's)
        int x = (int)((r.x1 + r.x2) / 2), y = (int)((r.y1 + r.y2) / 2);
        RECT cr{};
        HWND gw = (HWND)H->game_window();
        if (g_box_offscreen_fix && gw && GetClientRect(gw, &cr) && (x < cr.left || y < cr.top || x >= cr.right || y >= cr.bottom)) {
            if (!g_box_enters)
                H->log(M, SK_WARN, "world: the game saved box's OK (%d, %d) is outside the window (%ld x %ld): confirming it with Enter",
                       x, y, (long)cr.right, (long)cr.bottom);
            g_box_enters++;
        } else {
            char cmd[64];
            mouse::own_click(x, y); // BUG-0551: not the player's click
            if (g_box_aside_fix && coop_ui::step_aside(x, y, 0.6))
                H->log(M, SK_INFO, "world: the co-op window steps aside for the click on the game saved box");
            if (g_saved_box_fix) { // BUG-9057: hover first so captions release their acknowledgement focus
                snprintf(cmd, sizeof cmd, "move %d %d", x, y);
                H->command_exec(cmd, nullptr);
            }
            snprintf(cmd, sizeof cmd, g_box_cursor_fix ? "click %d %d left release" : "click %d %d", x, y);
            if (H->command_exec(cmd, nullptr) == 0)
                return;
        }
    }
    if (HWND w = (HWND)H->game_window()) {
        PostMessageW(w, WM_KEYDOWN, VK_RETURN, 0x001C0001);
        PostMessageW(w, WM_KEYUP, VK_RETURN, 0xC01C0001);
    }
}

bool saved_box_up() { return g_box_seen_at && g_box_watch_until > GetTickCount64(); }

static void box_tick()
{
    uint64_t now = GetTickCount64();
    if (now >= g_box_watch_until || g_box_task || now < g_box_next_check)
        return;
    g_box_next_check = now + (g_box_cursor_fix && !g_box_seen_at ? 50 : 200);
    g_box_task = true;
    H->run_outside_frame(box_task, nullptr);
}

static const char* (*g_save_blocker)();
static unsigned g_saves_posted; // tests: every save_game that posted the game's save
void set_save_blocker(const char* (*probe)()) { g_save_blocker = probe; }

static FILETIME g_saved_ft; // when the last save was posted (system time, as file times)
extern bool g_settle_reset_fix;
static uint64_t g_saved_base; // the slot's newest file write when the last save was posted (BUG-0276)
static unsigned g_stale_saves; // tests: shares whose save wrote nothing: saved again (BUG-0276)
static unsigned g_settle_waits; // tests: share saves held while the stage settled (BUG-0276)
static constexpr double kShareSettle = 2.0;

// the newest write time of a file in the slot folder (and one level below)
static uint64_t newest_write(const std::wstring& dir, int depth = 0)
{
    uint64_t best = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!wcscmp(fd.cFileName, L".") || !wcscmp(fd.cFileName, L".."))
            continue;
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
            if (depth < 1)
                best = std::max(best, newest_write(dir + L"\\" + fd.cFileName, depth + 1));
        } else {
            best = std::max(best, ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
        }
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

// BUG-0854: an adventure started from the galaxy menu (Galactic Adventures) has no campaign home planet; the
// campaign save (and the quit message, which saves first) read it as null: the fork's games faulted at
// cStarManager::GetPlanetRecord+0x2D. The adventure has its own menu to leave it; the mod neither saves nor posts
// the quit there (shares are not made in adventures, a load from one goes through load_now). Off: allowed (0.7.12).
static bool g_adventure_fix = true;
COOP_FIX("world.adventure_saves", "BUG-0854", g_adventure_fix, "world: no campaign save and no quit message from the mod while an adventure is played");

// BUG-1365: the game's own conditions for taking a Save message (0xB29960: 0xB2999F..0xB299B6): its save clock is
// stopped and SaveGame_Allowed is set. Unknown symbols: allowed (the old behaviour).
static bool g_save_allowed_fix = true;
COOP_FIX("world.save_allowed", "BUG-1365", g_save_allowed_fix, "world: a save is not posted while the game's previous save is still finishing (the game would drop it silently)");
unsigned g_saves_too_early; // tests
static bool g_save_allowed_fix_on() { return g_save_allowed_fix; }
bool save_may_start()
{
    static uintptr_t allowed = H->sym("SporeCoop::SaveGame_Allowed"), clock = H->sym("SporeCoop::SaveGame_Clock");
    if (!allowed || !clock || !skg::readable((void*)allowed, 1) || !skg::readable((void*)clock, 8))
        return true;
    return *(volatile uint8_t*)allowed != 0 && *(volatile uint32_t*)clock == 0 && *(volatile uint32_t*)(clock + 4) == 0;
}

// upstream BUG-1413 (0.7.16.1, ported 2026-12-03, BUG-9384): a Save the game drops is posted again once it takes one. Since BUG-1365 the mod's own saves wait for the
// game's Save handler to take them; a save the player asks for itself (the pause menu's Save, 0x1CD20F0 posted by the
// game's UI as save_game does) within ~1.5 s after one of the mod's (a world share for a joining guest, an autosave)
// was still dropped without a word (lab 20261121-003202, twoinst.session_restart: store writes 2 -> 2). The handler
// (SporeCoop::SaveGame_MessageHandler, hooked: it only looks) sees the message the game will drop now (its save clock
// runs or SaveGame_Allowed is 0, as save_may_start) and remembers it; resave_tick posts the save again through
// save_game (its blockers and the box watch as for every save of the mod) as soon as the game takes one, for up to 30 s
// and 5 times per dropped request. Off: dropped (0.7.16).
static bool g_resave_fix = true;
COOP_FIX("world.save_retry", "BUG-9384", g_resave_fix,
         "world: a save the game drops (the player's own save right after one of the mod's, its last save still finishing) is posted again once the game takes one");
constexpr uint32_t kSaveMsg = 0x1CD20F0;
using SaveHandler_t = bool(SK_THISCALL*)(void*, uint32_t, void*);
static SaveHandler_t o_SaveHandler;
static uint64_t g_resave_since, g_resave_next; // a dropped save waits since (tick count; 0 none), the next try
static int g_resave_tries;
static uint32_t g_resave_mode; // the game mode the dropped save was asked in (a quit after it: not made in the menu)
unsigned g_saves_dropped, g_saves_reposted, g_saves_lost; // tests (coop.save box)
// the mod's own posts not handled yet (a dropped one of them is BUG-1365's, left alone while world.save_allowed is
// off so that its twin still shows it); forgotten 2 s after the last post (a queue the game threw away)
static unsigned g_own_unhandled;
static uint64_t g_own_posted_at;
static bool g_save_allowed_fix_on();
static bool SK_THISCALL h_SaveHandler(void* self, uint32_t msg, void* data)
{
    if (msg == kSaveMsg) {
        if (g_own_unhandled && GetTickCount64() - g_own_posted_at > 2000)
            g_own_unhandled = 0;
        bool ours = g_own_unhandled > 0;
        if (ours)
            g_own_unhandled--;
        bool drops = !save_may_start(); // (the game's own +0x45 condition is left to it)
        if (drops) {
            g_saves_dropped++;
            if (g_resave_fix && !(ours && !g_save_allowed_fix_on()) && !g_resave_since && g_resave_tries < 5) {
                g_resave_since = GetTickCount64();
                g_resave_next = g_resave_since + 100;
                g_resave_mode = game::mode_id();
                H->log(M, SK_INFO, "world: the game drops a Save now (its last save is still finishing): it is made again "
                                   "as soon as the game takes one (BUG-1413)");
            }
        } else
            g_resave_tries = 0;
    }
    return o_SaveHandler(self, msg, data);
}

static void resave_tick()
{
    if (!g_resave_since)
        return;
    uint64_t now = GetTickCount64();
    bool left = game::mode_id() != g_resave_mode;
    if (!g_resave_fix || left || now - g_resave_since > 30000) {
        g_saves_lost++;
        g_resave_since = 0;
        H->log(M, SK_WARN, "world: a save the game dropped could not be made again (%s, BUG-1413)",
               left ? "the game left that mode first: a quit right after the save" : "30 s");
        return;
    }
    if (now < g_resave_next || !save_may_start())
        return;
    g_resave_next = now + 250;
    std::string err;
    if (save_game(err)) {
        g_saves_reposted++;
        g_resave_tries++;
        H->log(M, SK_INFO, "world: the dropped save is made now, %.1f s later (BUG-1413)", (now - g_resave_since) / 1000.0);
        g_resave_since = 0;
    } // else (an editor opens, the last box is still up, a planet in Space): later
}

static void install_save_hook()
{
    if (uintptr_t a = H->sym("SporeCoop::SaveGame_MessageHandler"))
        if (H->hook_create(M, (void*)a, (void*)h_SaveHandler, (void**)&o_SaveHandler) != 0)
            o_SaveHandler = nullptr;
}

// tests (BUG-1413): the Save message posted as the pause menu's Save button does (no check of the mod's)
bool post_player_save()
{
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm)
        return false;
    skg::vcall<void>(mm, 0x18 / 4, kSaveMsg, (void*)nullptr, (void*)nullptr, 0);
    return true;
}

bool save_game(std::string& err)
{
    using namespace skg;
    if (g_adventure_fix && game::mode_id() == modes::kScenario) {
        err = "finish or quit the adventure in its own menu before saving the campaign";
        return false;
    }
    // A save written while the game switches modes does not load again: the host's save for a
    // world share went into the game's message queue on the frame its evolution vote ended, the
    // editor opened while it was written, and the save (no cVisiblePlanet, extra rocks and
    // ornaments) kept every game that loaded it in LoadGame forever, frames running
    // (docs/re/creature.md "Saves made while an editor opens"). Not while an editor opens, is open,
    // or a mode switch is pending.
    if (const char* why = g_save_blocker ? g_save_blocker() : nullptr) {
        err = why;
        return false;
    }
    // BUG-0846: the previous save's box is still up: a new save would take it for its own confirmation
    if (g_saved_box_fix && g_saved_box_visible) {
        err = "waiting for the previous save's \"game saved\" box to close";
        return false;
    }
    // BUG-1365: the game's Save handler (SporeCoop::SaveGame_MessageHandler 0xB29960) drops the message, with no box and
    // no trace, while its last save is not finished: the save's clock still runs (SaveGame_Clock +0/+4 not zero) or
    // SaveGame_Allowed is 0 (cleared by a save, set again 1500 ms after its box's OK). A save posted then was reported
    // "saved" and never written (own_editor_drop: the test's save 1-2 s after the rejoin's share save). Now it is
    // refused with that reason; the callers try again (shares, autosave) and coop.save says why.
    if (g_save_allowed_fix && !save_may_start()) {
        err = "the previous save is still finishing (the game drops a save now): try again in a moment";
        g_saves_too_early++;
        return false;
    }
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? cdecl_call<void*>(get) : nullptr;
    if (!mm) {
        err = "no message manager";
        return false;
    }
    // space: the game saves only outside planets (a save made on a planet loads into a broken
    // state - verified: the space UI faults every frame), so wait until the player leaves it
    if (game::mode_id() == 0x1654C05) {
        uintptr_t ctx = H->sym("Simulator::GetCurrentContext");
        if (ctx && skg::cdecl_call<int>(ctx) == 0) {
            err = "leave the planet to save (space stage saves only in a solar system or the galaxy)";
            return false;
        }
    }
    // MessagePost like the pause menu button (4 arguments, as pushed at 0xE03149): the save then runs
    // in the game's own message processing. A synchronous MessageSend from our frame hook (inside
    // Present) deadlocked DXVK threads.
    vcall<void>(mm, 0x18 / 4, kSaveMsg, (void*)nullptr, (void*)nullptr, 0);
    g_saves_posted++;
    g_own_unhandled++; // upstream BUG-1413
    g_own_posted_at = GetTickCount64();
    GetSystemTimeAsFileTime(&g_saved_ft);
    g_saved_base = 0;
    if (g_settle_reset_fix) {
        std::string planet;
        bool missing = false;
        std::wstring slot = current_slot(planet, missing);
        g_saved_base = slot.empty() ? 0 : newest_write(slot);
    }
    g_saved_at = GetTickCount64();
    g_box_seen_at = 0;
    g_box_watch_until = g_saved_at + 30000;
    // Existing checkpoint and share saves count too. A pending milestone
    // already covered by this write does not need a second native save.
    if (g_autosave_enabled && g_autosave_world && g_autosave_world == modes::current_world()) {
        g_autosave_slot = current_db_dir(false);
        g_autosave_before = g_autosave_slot.empty() ? 0 : newest_write(g_autosave_slot);
        g_autosave_posted = g_autosave_slot.empty() ? 0 : g_saved_at;
        g_autosave_show_confirmation = false;
        g_autosave_silent = false; // (confirmed by this save's box)
        if (g_autosave_posted) g_autosave.event_pending = false;
    }
    return true;
}

bool silent_save(std::string& err)
{
    using namespace skg;
    if (g_adventure_fix && game::mode_id() == modes::kScenario) {
        err = "an adventure is played";
        return false;
    }
    if (const char* why = g_save_blocker ? g_save_blocker() : nullptr) {
        err = why;
        return false;
    }
    if (g_saved_box_fix && g_saved_box_visible) {
        err = "the previous save's box is up";
        return false;
    }
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? cdecl_call<void*>(get) : nullptr;
    if (!mm) {
        err = "no message manager";
        return false;
    }
    if (game::mode_id() == 0x1654C05) {
        uintptr_t ctx = H->sym("Simulator::GetCurrentContext");
        if (ctx && cdecl_call<int>(ctx) == 0) {
            err = "leave the planet to save (space stage saves only in a solar system or the galaxy)";
            return false;
        }
    }
    // the message's data: not null = no "game saved" box (its handler only compares it with 0). The message system keeps
    // its data as a counted object (vt 0 AddRef, vt 4 Release): a plain pointer crashed in MessagePost (2026-11-17,
    // TITAN): a static token with stub counting, never freed
    struct Token {
        static int __fastcall add_ref(void*, void*) { return 2; }
        static int __fastcall release(void*, void*) { return 1; }
        static void* __fastcall cast(void* self, void*, uint32_t) { return self; }
    };
    static void* s_vt[4] = {(void*)&Token::add_ref, (void*)&Token::release, (void*)&Token::cast, (void*)&Token::cast};
    static void* s_token[2] = {(void*)s_vt, nullptr};
    // MessageSend (vt 0x14) outside the frame, as the game's own leave-the-planet path sends it: posted from the frame hook
    // (vt 0x18) it hung the main thread in MessageSend's lock (2026-11-17, TITAN hang report)
    H->run_outside_frame([](void*) {
        uintptr_t get = H->sym("App::IMessageManager::Get");
        if (void* m = get ? skg::cdecl_call<void*>(get) : nullptr)
            skg::vcall<void>(m, 0x14 / 4, 0x689C9B9u, (void*)s_token, 0);
    }, nullptr);
    g_saves_posted++;
    return true;
}

static bool g_planet_missing; // the last share_now failed because the played planet has no file yet

// upstream BUG-1577 (0.8.2.x, ported 2026-12-03, BUG-9384): a world-share save posted while the host had the pause
// menu, the Sporepedia or a game dialog open ("Do you want to save your game?" of Save & Exit) raced with the player's
// own Save & Exit and broke the save slot (a LoadGame crash at 0x00BA7FA7 later). A share's save now waits until they
// close. Only the explicit pauses count (the pause menu's reason 0x4BF38A4, a modal window with its reason 0x4BF38A7,
// the Sporepedia's 0x4BF38A6 outside an editor), not the game's own short pauses (busy.h kShareGate).
// `coop.fix world.share_not_paused off`: the save goes out at once.
static bool g_share_not_paused_fix = true;
COOP_FIX("world.share_not_paused", "BUG-9384", g_share_not_paused_fix,
         "world: a world share's save waits while the host has the pause menu, the Sporepedia or a game dialog open (upstream BUG-1577)");
static unsigned g_pause_share_waits = 0;
static const char* share_pause_block_reason()
{
    if (!g_share_not_paused_fix || !time_paused())
        return nullptr;
    int menu = 0, modal = 0, pedia = 0;
    for (auto& [id, n] : pause_reasons()) {
        if (n <= 0)
            continue;
        if (id == 0x4BF38A4u)
            menu += n;
        else if (id == 0x4BF38A7u)
            modal += n;
        else if (id == 0x4BF38A6u)
            pedia += n;
    }
    uint32_t mode = game::mode_id();
    if (modal && coop_ui::game_modal_up() && !cinematic_playing() && !saved_box_up())
        return "a game dialog is open";
    if (menu)
        return "the pause menu is open";
    if (pedia && mode != modes::kEditor && mode != modes::kEdit)
        return "the Sporepedia is open";
    return nullptr;
}

struct PendingShare {
    uint8_t peer;
    uint64_t at;   // share from this tick count (files are written asynchronously after a save)
    bool need_save;
    uint64_t latest = 0; // ... once the saved box was seen, or at this tick count without it
    uint64_t next_try = 0;
    bool told = false;
    uint32_t mode = 0; // the game mode the save was made in
    int saves = 0;     // saves made for this share (the planet's file did not appear: save again)
    uint32_t tag = 0;  // the caller's tag, given back on a failure (coop.cpp: the guest's join serial)
    bool on_planet = false; // the last save was refused: the ship is on a planet (BUG-0382: share_wait)
    uint64_t asked = 0;     // BUG-9166: when the share was asked for (a save posted before it lacks what changed since)
    uint64_t posted = 0;    // when its save was posted
    bool waited = false;    // BUG-9166: logged once
    bool pause_said = false; // upstream BUG-1577: logged once while the pause menu / a game dialog is open
    bool held = false;      // BUG-9210: logged once
    bool entry_held = false; // BUG-9304: held this tick for the partners' villages of a live Tribe entry
};
static bool g_world_window_fix = true;
COOP_FIX("world.window_by_rate", "BUG-9236", g_world_window_fix,
         "world: a world transfer keeps only what the link delivers in a round trip + 0.2 s queued (game events wait less)");
static std::function<bool(uint8_t, uint64_t)> g_share_hold;
static bool (*g_entry_hold)(uint64_t); // BUG-9304 (tribe.one_entry_reload): set_entry_share_hold
static unsigned g_entry_holds, g_entry_hold_timeouts; // tests (BUG-9304): entry shares held, held until the 20 s
static uint32_t g_shared_loads; // BUG-9223: loads of a received copy of the host's world (coop.cpp own_dna_tick) // BUG-9210: home_nests: this player's own nest comes first
// BUG-0231: the final failure of a queued share ("cannot share the world"), for the caller's retry
static void (*g_share_failed)(uint8_t peer, uint32_t tag, bool planet_missing);
void set_share_failed(void (*f)(uint8_t peer, uint32_t tag, bool planet_missing)) { g_share_failed = f; }
static bool g_fail_next; // tests (coop.worldfix failnext): the next share_now fails once, not as planet-missing
static std::vector<PendingShare> g_pending;
extern bool g_share_reset_fix;

static std::map<uint8_t, double> g_share_asked; // BUG-0754: host time a share to the peer was asked for
double since_share(uint8_t peer)
{
    auto it = g_share_asked.find(peer);
    return it == g_share_asked.end() ? 1e9 : H->time_seconds() - it->second;
}

bool share_with(uint8_t peer, std::string& err, bool save_first, uint32_t tag)
{
    g_share_asked[peer] = H->time_seconds(); // BUG-0754
    if (save_first) {
        for (auto& p : g_pending)
            if (p.peer == peer && p.need_save) {
                p.tag = tag; // the newest caller's share
                return true; // already waiting for a save
            }
        PendingShare ps{peer, 0, true};
        ps.tag = tag;
        ps.asked = GetTickCount64();
        g_pending.push_back(ps);
        return true;
    }
    if (share_now(peer, err))
        return true;
    if (!g_planet_missing)
        return false;
    // a new game that was never saved (coop.share, save_before_share=0): save it first; sending
    // the slot without its file sent an older planet of the host
    err.clear();
    return share_with(peer, err, true, tag);
}

bool save_busy()
{
    uint64_t now = GetTickCount64();
    for (auto& p : g_pending)
        if (!p.need_save && (!g_share_reset_fix || !p.latest || now < p.latest + 5000))
            return true; // saved for a share, not written completely yet (at most 15 s: BUG-0140)
    if (g_silent_at && now < g_silent_at + 4000)
        return true; // BUG-9304: a silent autosave was sent (as alpha's uploads, 4 s for its files)
    return g_saved_at && now < g_saved_at + 10000 && g_box_seen_at < g_saved_at;
}

// BUG-0140: a host that left the session within the 10 s after a share save kept the entry for
// good (only tick(), which runs while hosting, removed it): save_busy() stayed true and coop.cpp
// re-posted every quit message, so the host could not leave the stage. The session end drops the
// shares and transfers that were for its players.
bool g_share_reset_fix = true;

// wave 2 fixes (tests: `coop.worldfix <name> 0` = the old behaviour)
static bool g_world_reset_fix = true;  // BUG-0074: the session end drops the guest's queued world loads
static bool g_drop_peer_fix = true;    // BUG-0166: shares for a player who left are dropped
static bool g_one_save_fix = true;     // BUG-0112: one save for every share that waits at the same time
static bool g_editor_load_fix = true;  // BUG-0157: a queued load never starts inside an editor
// upstream BUG-1537 (0.8.0, ported 2026-12-03, BUG-9384): Terrain::cTerrainSphere builds planet heightmaps and nest
// stamps on D3D9 render targets. A guest load started while the window was minimized (Present stopped, then 3 device
// Resets mid-load) dropped nest-stamped terrain 1.3-3.0 m below the host's (flooded lowlands, sea-monster kills on the
// host's dry land). A queued load now waits in the galaxy menu while the window is minimized or the D3D9 device is lost
// or settling after a Reset. `coop.fix world.load_active_device off`: loads at once whatever the device does.
static bool g_active_device_fix = true;
COOP_FIX("world.load_active_device", "BUG-9384", g_active_device_fix,
         "world: a queued world load waits while the game window is minimized or the D3D9 device is lost or resetting (upstream BUG-1537)");
static bool g_device_lost = false;
static double g_device_reset_at = -100.0;
static bool g_test_device_busy = false; // tests (`coop.worldfix devbusy 1|0`)
static unsigned g_device_load_waits = 0;
constexpr double kDeviceResetSettle = 1.5;
static void on_device_event(void*, int ev, void*)
{
    if (ev == SK_EV_DEVICE_LOST) {
        g_device_lost = true;
    } else if (ev == SK_EV_DEVICE_RESET) {
        g_device_lost = false;
        g_device_reset_at = H ? H->time_seconds() : 0.0;
    }
}
static const char* device_load_blocker(double now)
{
    if (!g_active_device_fix)
        return nullptr;
    if (g_test_device_busy)
        return "D3D9 device held (test)";
    HWND w = H ? (HWND)H->game_window() : nullptr;
    if (w && IsIconic(w))
        return "game window is minimized";
    if (g_device_lost)
        return "D3D9 device is lost";
    if (void* dev = H ? H->d3d_device() : nullptr; dev && skg::readable(dev, 4)) {
        void** vt = *(void***)dev;
        if (vt && skg::readable(vt + 3, 4) && vt[3]) {
            typedef HRESULT(WINAPI* TestCoopFn)(void*);
            if (((TestCoopFn)vt[3])(dev) != S_OK) // IDirect3DDevice9::TestCooperativeLevel
                return "D3D9 device is not cooperative";
        }
    }
    if (g_device_reset_at > 0.0 && now >= g_device_reset_at && now - g_device_reset_at < kDeviceResetSettle)
        return "D3D9 device settling after Reset";
    return nullptr;
}
static bool g_load_start_fix = true;
COOP_FIX("world.load_starting", "BUG-9240", g_load_start_fix,
         "world: a load started from the galaxy menu counts as coming until the game is in it (nothing else starts meanwhile)");
static double g_menu_load_posted = -1e9; // BUG-9240: when a menu load was posted
static std::string g_menu_load_file; // BUG-9268: the save file of that load
COOP_FIX("core.share_reset", "BUG-0140", g_share_reset_fix, "world: the session end drops the shares and transfers of its players");
COOP_FIX("world.world_reset", "BUG-0074", g_world_reset_fix, "world: the session end drops the guest's queued world loads");
COOP_FIX("world.share_drop_peer", "BUG-0166", g_drop_peer_fix, "world: shares for a player who left are dropped");
COOP_FIX("world.share_one_save", "BUG-0112", g_one_save_fix, "world: one save for every share that waits at the same time");
// BUG-9166: a share asked for while another share's save is being written went out with that save, made before the
// reason for the share (2026-11-13: three home nests made 2 s apart after a migration; the second guest's world came
// from the save posted for the first one, without its own new nest: "the host's home nest has no nest herd here").
// Such a share now waits until that save is done and gets a save of its own. Off: it goes out with the older save.
static bool g_fresh_save_fix = true;
COOP_FIX("world.share_fresh_save", "BUG-9166", g_fresh_save_fix,
         "world: a share asked for after another share's save was posted waits for a save of its own");
// BUG-0276: the host's share save posted 70 ms after the game entered the Tribe stage was never
// written (no "game saved" box, no file); after 10 s the share went out anyway with the slot's
// previous files, a Creature save, and every guest loaded Creature while the host played Tribe.
// A share save now waits until the stage has been playable for kShareSettle, and a share without
// its box is sent only when a file of the slot was written after the save was posted (else: save
// again, up to three times). Off: the old timing (0.7.3.0).
// BUG-0332: the ground a game renders for the terrain stamps it applies live (the ~56 of a live Creature -> Tribe
// change: villages, tribe spawn markers) is not the ground a load of the same save gives: every guest (it loads the
// host's save) had plateaus 0.5-14 m off the host's, and the host's own reload of that save gave exactly the guests'
// (lab 20261106-043244; docs/re/tribe.md#tribe-terrain-stamps). A rebuild started by the mod gave a third ground. So
// after a live Creature -> Tribe change the host loads its own share save once it has gone out, as the guests do:
// every game then has the ground any later load gives. Off: the host keeps its live ground (0.7.8).
bool g_host_reload_fix = true;
COOP_FIX("tribe.host_reload", "BUG-0332", g_host_reload_fix,
         "tribe: after the live Creature -> Tribe change the host loads its own share save, so its ground is the guests'");
static bool g_reload_due;     // set by the stage change, done after the next share save went out
static uint32_t g_host_reloads;
void host_reload_after_share()
{
    if (g_host_reload_fix)
        g_reload_due = true;
}
uint32_t host_reloads() { return g_host_reloads; }
// BUG-1054: the reload is due for the world of the live change only. A session that ended before the share went out
// left it set: after the host loaded another game, its first share of a later session loaded the host's game again
// (an unexpected reload a few seconds after a guest joined). Reset when the world changes (lifecycle.h); a session end
// in the same live world keeps it (that world's ground still differs from the share save's, BUG-0332).
// Off (`coop.fix tribe.host_reload_reset off`): kept until a share goes out (0.7.13).
static bool g_reload_reset_fix = true;
COOP_FIX("tribe.host_reload_reset", "BUG-1054", g_reload_reset_fix, "tribe: the host's reload after the live Tribe change is forgotten when the host's world changes before its share went out");
WORLD_STATE("world.host_reload", &g_reload_reset_fix, [] { g_reload_due = false; }, []() -> size_t { return g_reload_due ? 1 : 0; });
// BUG-0332: from the reload's start until the host plays Tribe again (at most 60 s): the guests are told why the
// host left (PF_RESYNC), not "left for the main menu"
static double g_reload_at = -1;
static bool g_reload_left;
bool host_reloading()
{
    if (g_reload_at < 0)
        return false;
    bool tribe = game::mode_id() == modes::kTribe;
    if (!tribe)
        g_reload_left = true;
    if ((g_reload_left && tribe) || H->time_seconds() - g_reload_at > 60.0)
        g_reload_at = -1;
    return g_reload_at >= 0;
}

bool g_share_settle_fix = true;
COOP_FIX("world.share_settle", "BUG-0276", g_share_settle_fix, "world: a share save waits for a settled stage and is not sent stale");
// BUG-0276 (reopened, wave 8): the settle clock above was the "playable since" of the via-menu load,
// which a stage change with an avatar in both stages (Creature -> Tribe) or a Space context change
// (home planet -> solar system) never restarted: the share saves still went out 9-75 ms into the
// new stage / place (Tribe: dropped, the Creature files sent; Space: every guest loaded a ship that
// went down to the planet). With this switch the share's clock restarts at every mode or place
// change, and a share without its box is stale unless a file of the slot is newer than the newest
// one before the save was posted (the 2 s slack let the previous save's files pass).
bool g_settle_reset_fix = true;
COOP_FIX("world.share_settle_reset", "BUG-0276", g_settle_reset_fix, "world: a share save waits 2 s after every stage or place change; files older than the save are stale");
// BUG-0301: the place above is coop.cpp's g_world, updated after world::tick in the frame: in the
// frame the host's ship left its home planet the game's context (Simulator::GetCurrentContext, read
// by save_game) already said "solar system" while the place still said "planet, settled for 80 s",
// and the share save went out in that frame (the guests' ships went down to the planet, BUG-0287
// again). With this switch the Space context, read in the same frame as the save, restarts the
// settle clock too.
bool g_settle_ctx_fix = true;
COOP_FIX("world.share_settle_context", "BUG-0301", g_settle_ctx_fix, "world: a Space share save also waits 2 s after the game's own context change (planet / solar system / galaxy) of the same frame");
COOP_FIX("world.load_in_editor", "BUG-0157", g_editor_load_fix, "world: a queued load never starts inside an editor");
COOP_FIX("world.busy_slot", "BUG-0035", slotfs::g_busy_fix, "world: a received world never moves or overwrites the slot being played");
COOP_FIX("world.slot_match", "BUG-0087", slotfs::g_match_fix, "world: a received world goes only into its own host's co-op slot");
COOP_FIX("world.write_check", "BUG-0105", slotfs::g_write_fix, "world: a world whose files could not be written is not loaded");
COOP_FIX("world.slot_fallback", "BUG-0254", slotfs::g_fallback_fix, "world: a slot that cannot be replaced (a file in use) gives way to another slot");
COOP_FIX("world.staged_move", "BUG-0848", slotfs::g_staged_move_fix, "world: the received world's final folder move is tried again for 1.5 s when a file in it is held for a moment (Windows error 5 / 32)");
COOP_FIX("world.share_complete", "BUG-0847", slotfs::g_collect_fix, "world: a share whose save files cannot all be read completely fails and is tried again (off: the unreadable files are left out)");
COOP_FIX("world.tmp_cleanup", "BUG-0254", slotfs::g_cleanup_fix, "world: leftovers of interrupted world writes are tidied (under a mutex)");
static unsigned g_share_saves;         // saves posted for shares (tests)
static unsigned g_collect_failures;    // tests (BUG-0847): shares refused because a save file could not be read
// BUG-0284: the game's own reset for the galaxy menu (0xB32C30) clears the player's record
// (SpacePlayerData: empire id, cached cEmpire*, colonies) before it reads the slot's stars. A game
// fault while the stage was left (a tribe citizen's WalkTo, handled by the game's own exception
// handler) cut that reset short, so the menu still held the old world's empire; our load then read
// the stars of another slot, the star manager wrote stars.db back and asked for the player's home
// planet: the old planet id indexed a star of the new galaxy without planets (null read in
// cStarRecord::GetPlanetRecord). A load from the menu first clears a player record left there.
// Off: the old behaviour (0.7.3.0).
static bool g_menu_player_fix = true;
COOP_FIX("world.menu_player", "BUG-0284", g_menu_player_fix, "world: a load from the galaxy menu clears the old world's player empire a broken stage exit left behind");
static unsigned g_menu_player_cleared; // tests
static unsigned g_shares_dropped;      // shares dropped because their player left (tests)
static unsigned g_loads_dropped;       // guest: queued loads dropped at a session end (tests)
static unsigned g_loads_held;          // guest: queued loads moved behind an editor (tests)
static std::string g_intro_planet;
static uint32_t (*g_host_stage)();
static bool g_local_intro = true;
COOP_FIX("world.personal_space_intro", "BUG-9071", g_local_intro,
         "Space: let a guest finish its first flight before loading the shared orbital save");

void begin_local_space_intro()
{
    if (g_local_intro) g_intro_planet = modes::current_world_name();
}

void reset_shares()
{
    g_checkpoint_reload = {};
    g_sent_resume.clear();
    if (!g_share_reset_fix)
        return;
    if (!g_pending.empty() || !g_out.empty())
        H->log(M, SK_INFO, "world: the session ended: %u share(s) and %u transfer(s) dropped",
               (unsigned)g_pending.size(), (unsigned)g_out.size());
    g_pending.clear();
    g_out.clear();
    g_drain.clear();
}

// BUG-0074: a guest's received world that waits for its editor to close (g_deferred), a load
// queued for the galaxy menu (g_via_menu) and a half-received transfer (g_in) belonged to the session:
// after a Leave the player's own game was quit and the old host's world loaded once the editor closed.
// The player's own coop.load stays. (g_deferred and g_via_menu are defined further down.)
static void drop_share_loads();

static void reset_launch_offers();
static void reset_campaign_setup();

void on_session_end()
{
    autosave_world(0);
    reset_launch_offers();
    g_wait_resume = {};
    reset_campaign_setup();
    g_intro_planet.clear();
    if (g_world_reset_fix)
        drop_share_loads();
}

bool share_waits_for_planet()
{
    for (auto& p : g_pending)
        if (p.need_save && p.on_planet)
            return true;
    return false;
}

bool save_pending()
{
    for (auto& p : g_pending)
        if (p.need_save)
            return true;
    return false;
}

static bool queue_slot(uint8_t peer, const std::wstring& slot, const std::string& cur_planet,
                       bool historical, std::string& err);

static bool checkpoint_checksum(const std::wstring& slot, uint32_t& crc)
{
    FILE* marker = _wfopen((slot + L"\\sporecoop.txt").c_str(), L"rb");
    unsigned value = 0;
    bool ok = marker && fscanf(marker, "host_slot %8x", &value) == 1;
    if (marker) fclose(marker);
    if (ok) crc = value;
    return ok;
}

bool share_now(uint8_t peer, std::string& err)
{
    std::string cur_planet;
    std::wstring slot = current_slot(cur_planet, g_planet_missing);
    if (g_fail_next) { // tests: a failure other than "planet file missing" (BUG-0231)
        g_fail_next = false;
        g_planet_missing = false;
        err = "test failure (coop.worldfix failnext)";
        return false;
    }
    if (g_planet_missing) {
        err = "your game (" + cur_planet.substr(0, cur_planet.size() - 4) + ") is not saved yet: save it (pause menu)";
        return false;
    }
    if (slot.empty()) {
        err = "no saved game found (save the game before hosting)";
        return false;
    }
    return queue_slot(peer, slot, cur_planet, false, err);
}

static bool queue_slot(uint8_t peer, const std::wstring& slot, const std::string& cur_planet,
                       bool historical, std::string& err)
{
    Out o;
    o.peer = peer;
    // BUG-0847: a file that cannot be read completely (Windows: held by a scanner, or still being
    // written) fails the share; the caller tries again (coop.cpp, BUG-0231) instead of the guest
    // loading the slot without it
    std::string cerr;
    if (!slotfs::collect(slot, o.files, cerr)) {
        H->log(M, SK_WARN, "world: not sharing %s with player %u: %s", narrow(slot).c_str(), peer, cerr.c_str());
        g_collect_failures++;
        err = cerr;
        return false;
    }
    if (o.files.empty()) {
        err = "save folder is empty";
        return false;
    }
    if (historical) {
        std::sort(o.files.begin(), o.files.end(), [](const File& a, const File& b){ return a.rel < b.rel; });
    } else if (!creations::archive_world_designs(o.files, err)) return false;
    if (o.files.size() > kMaxWorldFiles) { err = "too many files in the save"; return false; }
    uint32_t crc = 0, total = 0;
    for (auto& f : o.files) {
        if (f.data.size() > kMaxWorldBytes - total) { err = "world transfer exceeds its size limit"; return false; }
        crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
        crc = net::crc32_update(crc, f.data.data(), f.data.size());
        total += (uint32_t)f.data.size();
    }
    if (historical) {
        uint32_t expected;
        if (!checkpoint_checksum(slot, expected) || expected != crc) {
            err = "launch checkpoint failed its saved checksum";
            return false;
        }
    }
    o.world_id = crc;
    int food = 0;
    if (g_resume_world && !historical && game::mode_id() == modes::kCell &&
        modes::current_world() && cellsync::food_total(food)) {
        LARGE_INTEGER counter{};
        QueryPerformanceCounter(&counter);
        static uint64_t serial;
        o.receipt = (uint64_t(counter.QuadPart) << 16) ^ ++serial ^ (uint64_t(GetCurrentProcessId()) << 32);
        if (o.receipt) {
            g_sent_resume.push_back({o.receipt, slot, modes::current_world(), game::stage_epoch(modes::kCell),
                                    newest_write(slot), food});
            if (g_sent_resume.size() > 32) g_sent_resume.pop_front();
        }
    }
    if (g_share_hook) { // reliable and ordered: ahead of the offer (sent by tick)
        std::vector<const std::vector<uint8_t>*> fs;
        for (auto& f : o.files)
            fs.push_back(&f.data);
        g_share_hook(peer, fs);
    }
    o.planet = narrow(slot.substr(slot.find_last_of(L'\\') + 1));
    if (cur_planet.size() > 4) // a slot holds several planets: the one being played
        o.planet = cur_planet.substr(0, cur_planet.size() - 4);
    else // from a menu: some planet of the slot
        for (auto& f : o.files)
            if (is_planet_file(f.rel)) {
                o.planet = f.rel.substr(0, f.rel.size() - 4);
                break;
            }
    H->log(M, SK_INFO, "world: sharing %s, planet %s (%u files, %u bytes, id %08X) with player %u",
           narrow(slot).c_str(), o.planet.c_str(), (unsigned)o.files.size(), total, crc, peer);
    o.header_sent = false;
    // a newer world replaces a transfer to the same player that is still running (a guest that left
    // and joined again gets the same id): both used to send chunks in turn, the guest wrote the old
    // one's chunks into the new world and dropped it (checksum mismatch). The guest starts over at
    // the new offer; whatever of the old transfer is already on the way arrives before it.
    for (auto& q : g_out)
        if (q.peer == peer && !q.done) {
            q.done = true;
            H->log(M, SK_INFO, "world: the transfer to player %u is replaced by a newer one", peer);
        }
    g_out.push_back(std::move(o));
    // offer is sent by tick() so it is ordered before the files
    return true;
}

// Every load runs from the galaxy menu, outside the frame, once the menu has settled (see load_slot)
struct ViaMenu {
    bool on = false;
    std::wstring slot;
    std::string planet;
    double since = 0, posted = 0;
    bool share = false; // a received world (not the player's own coop.load)
    std::string host;
    bool dev_wait_told = false; // upstream BUG-1537: logged once per queued load while the device is inactive
};
static ViaMenu g_via_menu;
static bool g_intro_offer_checked;

// a load that waits while the player is in an editor (host: "" for the player's own coop.load)
struct Deferred {
    bool on = false;
    std::wstring slot;
    std::string planet, host;
    double back_since = 0;
};
static Deferred g_deferred;
// BUG-9208: a guest's first-creature editor is requested (or open): a received world waits for it like for an open
// editor, also in the frames before the editor mode starts
static bool g_editor_hold;
void hold_for_editor(bool on) { g_editor_hold = on; }
static const double kMenuSettle = 3.0, kStageSettle = 3.0;
static double g_menu_since; // when the galaxy menu came up (0: not in it, or a load started from it)
static double g_stage_since;    // when the current stage mode began (0: not in a stage)
static double g_playable_since; // when the local player got something to control in it (0: not yet)
static double g_share_settled_since; // ... and since the last mode or place change (BUG-0276, shares)
static uint32_t g_settle_mode, g_settle_place;
static int g_settle_ctx = -1; // Simulator::GetCurrentContext in Space (BUG-0301), -1 elsewhere
static uint32_t (*g_place)();
static uint32_t g_stage_mode;
static bool (*g_playing)();
static bool load_now(const std::wstring& slot, const std::string& planet_file, std::string& err);
static bool in_stage(uint32_t m);

// The galaxy menu's intro cinematic "GGE_intro" (camera flight over the galaxy, ~10 s, started ~16 s
// after the menu came up; docs/re/space.md 7.9). A load started from the menu while it plays left it
// "playing" in the next stage forever: cCinematicManager +0x2C stays 2, the HUD is hidden and the
// input lock it holds (cGameInputManager +0x110) eats every click; nothing in a stage ends it (the
// menu's handler of its end message is gone, Enter only ends captions). The mod ends it natively
// (EndCinematic: stop, release the input lock, post the end message 0x44F1189 that the menu handles)
// before every load from the menu, and in a stage whenever it is found still running.
constexpr uint32_t kMenuIntroId = 0x8915F9BBu; // FNV hash of "GGE_Intro" (the registry id, both builds)
constexpr uintptr_t kCineState = 0x2C, kCineId = 0x148;
static uint32_t g_intros_ended;
static double g_intro_seen;

static void* cinematic_mgr()
{
    uintptr_t get = H->sym("Simulator::cCinematicManager::Get");
    return get ? skg::cdecl_call<void*>(get) : nullptr;
}

uint32_t cinematic_id()
{
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    return cm && *(uint32_t*)(cm + kCineState) ? *(uint32_t*)(cm + kCineId) : 0;
}

// ends the running cinematic when it is the menu intro (or any, with any=true); true if it did
static bool end_menu_intro(bool any, const char* where)
{
    uintptr_t end = H->sym("SporeCoop::cCinematicManager_EndCinematic");
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    if (!cm || !end || !*(uint32_t*)(cm + kCineState))
        return false;
    uint32_t id = *(uint32_t*)(cm + kCineId);
    if (id != kMenuIntroId && !any)
        return false;
    // BUG-0654: the menu's own intro ended in the menu before a load is the designed step (about 1600 WARN lines
    // in two days of lab runs, every one of them this case; "in a stage" stopped with BUG-0626): an INFO line.
    // Any other cinematic, or the intro found in a stage, stays a WARN.
    if (id == kMenuIntroId && game::mode_id() == modes::kMenu)
        H->log(M, SK_INFO, "world: the galaxy menu intro (%08X) ended %s, in the menu (BUG-0654)", id, where);
    else
        H->log(M, SK_WARN, "world: cinematic %08X still playing %s: ended it", id, where);
    skg::thiscall<void>(end, cm);
    g_intros_ended++;
    return true;
}

// in a stage: the menu intro left over from a load (a world received while it played); outside the
// frame, after 1 s (it is never legitimately running there)
static void menu_intro_tick()
{
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    bool stuck = cm && in_stage(game::mode_id()) && *(uint32_t*)(cm + kCineState) &&
                 *(uint32_t*)(cm + kCineId) == kMenuIntroId;
    double now = H->time_seconds();
    if (!stuck) {
        g_intro_seen = 0;
        return;
    }
    if (!g_intro_seen)
        g_intro_seen = now;
    if (now - g_intro_seen < 1.0 || g_intro_seen < 0)
        return;
    g_intro_seen = -1; // once per sighting
    H->run_outside_frame([](void*) { end_menu_intro(false, "in a stage"); }, nullptr);
}

// BUG-0626 (class of BUG-0607): the menu's intro starts ~16 s after the galaxy menu came up even when a load left
// the menu before (docs/re/space.md 7.9, docs/re/tribe.md#tribe-intro-camera): a host that loaded a Tribe save
// within 16 s had it start in the stage, here while the share's save and its "game saved" box ran; ended there (a
// second later by menu_intro_tick, or in the same call), the host's view stayed at the camera of that moment: the
// minimap and real clicks did nothing for the whole session (play_tribe "host: the minimap takes the view", 3 of 12
// runs whose intro came before the box, 0 of 48 with the other order; tribe_intro_camera 20261106-124414: ending it
// in the same call was not enough). Now the intro does not start outside the galaxy menu: it belongs to the menu,
// and nothing of a stage waits for it. Off: it plays and menu_intro_tick ends it after 1 s (0.7.8).
static bool g_intro_at_once_fix = true;
COOP_FIX("world.intro_at_once", "BUG-0626", g_intro_at_once_fix,
         "world: the galaxy menu intro does not start after a load (outside the menu), so it never takes a stage's camera");
using PlayCinematicFn = int(SK_THISCALL*)(void*, const char*, int, int, int, int, int);
static PlayCinematicFn o_PlayCinematic;
static uint32_t g_intros_at_once;
static int SK_THISCALL h_PlayCinematic(void* mgr, const char* name, int a, int b, int c, int d, int e)
{
    if (g_intro_at_once_fix && name && !_stricmp(name, "GGE_intro") && game::mode_id() != modes::kMenu) {
        g_intros_at_once++;
        H->log(M, SK_INFO, "world: the galaxy menu intro would start outside the menu (mode %08X): not started (BUG-0626)",
               game::mode_id());
        return 0; // as PlayCinematic without a cinematic (its caller, GalaxyGameEntry_IntroMessages, ignores it)
    }
    // BUG-0607: when and in which mode it starts (the timer fires ~15.85 s after the menu came up; after a load
    // requested just before, in the next frame, already in the Loading mode 01654C08)
    if (name && !_stricmp(name, "GGE_intro"))
        H->log(M, SK_INFO, "world: the galaxy menu intro starts (mode %08X)", game::mode_id());
    return o_PlayCinematic(mgr, name, a, b, c, d, e);
}
// tests (BUG-0167, coop_tribe_camera_null.py): the menu intro's timer firing in the first frames of a stage, made on
// purpose (`coop.introstage`): the natural race needs a join ~12.5 s after the guest's menu came up, which a slow lane
// misses (its console answers later than that). Started as the menu's handler starts it, through the BUG-0626 hook
// (world.intro_at_once on: not started), in the first tick the game is in a stage after the next load.
static bool g_intro_in_stage;
void arm_intro_in_stage() { g_intro_in_stage = true; }
static void intro_in_stage_tick()
{
    if (!g_intro_in_stage || !in_stage(game::mode_id()))
        return;
    g_intro_in_stage = false;
    uintptr_t get = H->sym("Simulator::cCinematicManager::Get");
    void* cm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (cm && o_PlayCinematic) {
        H->log(M, SK_INFO, "world: tests: the galaxy menu intro started in the first tick of the stage (mode %08X, BUG-0167)",
               game::mode_id());
        h_PlayCinematic(cm, "GGE_intro", 1, 0, 0, 0, 0);
    }
}

// BUG-0938: the galaxy menu shows its splash (logos, then the legal lines with "Online Interactions Not Rated by the
// ESRB") step by step from a table in GalaxyGameEntry (+0x204 + 12 * step: window id, delay, time shown; 0xDEAC80 shows
// a step's window and hides it when its time is up, 0xDEA510 ends the splash). That update runs only in the menu: a
// player who joins from the menu while a step is up (the legal lines stand 4.1 s) takes it into the stage, where it
// stays over the play until the next visit of the menu (a guest's Civ play in the 0.7.12 final check). In a stage the
// splash's windows are hidden as their own step's end hides them. Off (`coop.fix world.menu_splash off`): as 0.7.12.
static bool g_splash_fix = true;
COOP_FIX("world.menu_splash", "BUG-0938", g_splash_fix,
         "world: the galaxy menu's logos and legal lines left up by a join from the menu are hidden in the stage");
static uint32_t g_splash_hidden;
static double g_splash_checked = -100;
constexpr uint32_t kSplashGroups[2] = {0x06776FE0u, 0x06776FE1u}; // (0xDEA510 hides these two at the splash's end)

static void hide_menu_splash(void*)
{
    uintptr_t gp = H->sym("SporeCoop::GalaxyGameEntry_ptr");
    uint8_t* gge = gp && !IsBadReadPtr((void*)gp, 4) ? *(uint8_t**)gp : nullptr;
    if (!gge || IsBadReadPtr(gge + 0x204, 6 * 12) || !in_stage(game::mode_id()))
        return;
    uint32_t ids[8];
    for (int k = 0; k < 6; k++)
        ids[k] = *(uint32_t*)(gge + 0x204 + 12 * k);
    ids[6] = kSplashGroups[0];
    ids[7] = kSplashGroups[1];
    sui::Win root = sui::main_window();
    for (uint32_t id : ids) {
        sui::Win w = id ? sui::find(root, id) : nullptr;
        if (!w || !sui::visible(w))
            continue;
        bool shown = true; // drawn: every parent visible too
        for (sui::Win p = sui::parent(w); p && shown; p = sui::parent(p))
            shown = sui::visible(p);
        if (!shown)
            continue;
        sui::set_visible(w, false);
        g_splash_hidden++;
        H->log(M, SK_INFO, "world: the galaxy menu's splash window %08X was up in the stage (mode %08X): hidden (BUG-0938, %u)",
               id, game::mode_id(), g_splash_hidden);
    }
}

static void menu_splash_tick()
{
    double now = H->time_seconds();
    if (!g_splash_fix || !in_stage(game::mode_id()) || now - g_splash_checked < 1.0)
        return;
    g_splash_checked = now;
    H->run_outside_frame(hide_menu_splash, nullptr); // (UI: outside the frame)
}

static void install_intro_hook()
{
    if (uintptr_t a = H->sym("Simulator::cCinematicManager::PlayCinematic"))
        H->hook_create(M, (void*)a, (void*)h_PlayCinematic, (void**)&o_PlayCinematic);
}

// coop_ui.cpp: the galaxy menu plays its intro right now (its input lock drops every click on the
// menu, our "Co-op" item too); cheap, callable in the frame
bool menu_intro_playing()
{
    uint8_t* cm = game::mode_id() == modes::kMenu ? (uint8_t*)cinematic_mgr() : nullptr;
    return cm && *(uint32_t*)(cm + kCineState) && *(uint32_t*)(cm + kCineId) == kMenuIntroId;
}

bool cinematic_playing()
{
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    return cm && *(uint32_t*)(cm + kCineState);
}

bool time_paused()
{
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get");
    uint8_t* tm = get ? skg::cdecl_call<uint8_t*>(get) : nullptr;
    return tm && (tm[0x48] & 1);
}

static void pause_walk(const uint8_t* n, const uint8_t* anchor, const uint8_t* arr, std::vector<std::pair<uint32_t, int>>& out,
                       int depth)
{
    if (!n || n == anchor || depth > 64 || !skg::readable(n, 0x18))
        return;
    pause_walk(*(const uint8_t* const*)(n + 4), anchor, arr, out, depth + 1);
    int idx = *(const int*)(n + 0x14);
    int cnt = idx >= 0 && idx < 256 && skg::readable(arr + idx * 8, 4) ? *(const int*)(arr + idx * 8) : 0;
    if (cnt)
        out.push_back({*(const uint32_t*)(n + 0x10), cnt});
    pause_walk(*(const uint8_t* const*)n, anchor, arr, out, depth + 1);
}

std::vector<std::pair<uint32_t, int>> pause_reasons()
{
    std::vector<std::pair<uint32_t, int>> out;
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get");
    const uint8_t* tm = get ? skg::cdecl_call<const uint8_t*>(get) : nullptr;
    if (!tm || !skg::readable(tm, 0x6C))
        return out;
    const uint8_t* anchor = tm + 0x50;
    pause_walk(*(const uint8_t* const*)(anchor + 8), anchor, *(const uint8_t* const*)(tm + 0x68), out, 0);
    return out;
}

void time_pause(uint32_t reason, bool on)
{
    static uintptr_t get = H->sym("Simulator::cGameTimeManager::Get"), pause = H->sym("Simulator::cGameTimeManager::Pause"),
                     resume = H->sym("Simulator::cGameTimeManager::Resume");
    void* tm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (tm && pause && resume)
        skg::thiscall<int>(on ? pause : resume, tm, reason);
}

uint32_t cinematic_pause_slot()
{
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    return cm && skg::readable(cm + 0x160, 4) ? *(uint32_t*)(cm + 0x160) : 0;
}

bool cinematic_pause_resume()
{
    if (!cinematic_pause_slot())
        return false;
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    static uint8_t data[0x40];
    if (!mm)
        return false;
    skg::vcall<void>(mm, 0x14 / 4, 0x46AC986u, (void*)data, 0); // MessageSend (as EndCinematic sends its end)
    return true;
}

bool end_cinematic(const char* where)
{
    uintptr_t end = H->sym("SporeCoop::cCinematicManager_EndCinematic");
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    if (!cm || !end || !*(uint32_t*)(cm + kCineState))
        return false;
    H->log(M, SK_WARN, "world: cinematic %08X still playing %s: ended it", *(uint32_t*)(cm + kCineId), where);
    skg::thiscall<void>(end, cm);
    return true;
}

// the game's quit message: saves and leaves any stage for the galaxy menu (in space the planet first)
bool post_quit_to_menu(std::string& err)
{
    if (g_adventure_fix && game::mode_id() == modes::kScenario) { // BUG-0854
        err = "leave the adventure through its own menu";
        return false;
    }
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm) {
        err = "no message manager";
        return false;
    }
    // MessagePost (4 arguments, as save_game): handled in the game's own message processing,
    // outside our frame hook
    skg::vcall<void>(mm, 0x18 / 4, 0x4715068u, (void*)nullptr, (void*)nullptr, 0);
    game::stage_leaving("quit to the galaxy menu posted"); // BUG-0264
    return true;
}

static void launch_load_failed(const std::wstring& slot);

static void via_menu_tick()
{
    double now = H->time_seconds();
    uint32_t mode = game::mode_id();
    if (mode != modes::kMenu)
        g_menu_since = 0;
    else if (!g_menu_since)
        g_menu_since = now;
    if (!in_stage(mode))
        g_stage_since = 0;
    else if (!g_stage_since || mode != g_stage_mode)
        g_stage_since = now;
    g_stage_mode = mode;
    if (!g_stage_since || (g_playing && !g_playing()))
        g_playable_since = 0;
    else if (!g_playable_since)
        g_playable_since = now;
    uint32_t place = g_place ? g_place() : 0;
    int ctx = -1;
    if ((g_settle_ctx_fix || !g_intro_planet.empty()) && mode == modes::kSpace) {
        uintptr_t get = H->sym("Simulator::GetCurrentContext");
        ctx = get ? skg::cdecl_call<int>(get) : -1;
    }
    if (!g_playable_since)
        g_share_settled_since = 0;
    else if (!g_share_settled_since || mode != g_settle_mode || place != g_settle_place || ctx != g_settle_ctx)
        g_share_settled_since = now;
    g_settle_mode = mode;
    g_settle_place = place;
    g_settle_ctx = ctx;
    if (g_local_intro && g_intro_planet.empty() && !g_intro_offer_checked && g_via_menu.on &&
        g_via_menu.share && g_via_menu.planet == modes::current_world_name() &&
        g_host_stage && g_host_stage() == modes::kSpace &&
        ((mode == modes::kCiv && civ::founder_space_ready()) || (mode == modes::kSpace && ctx == 0))) {
        g_intro_offer_checked = true;
        if (creations::needs_local_space_intro(narrow(g_via_menu.slot + L"\\" + widen(g_via_menu.planet)),
                                              mode == modes::kCiv)) {
            begin_local_space_intro();
            if (mode == modes::kCiv && creations::schedule_training_restart())
                g_feed("Open Civilization History and confirm your saved spacecraft to restart flight training with your captain.");
            else g_feed(mode == modes::kCiv ? "Your partner is in orbit. Open History to design your own spacecraft."
                                            : "Your partner is in orbit. Finish your flight training when you are ready.");
        }
    }
    // The received save is staged in a different slot. Only the load waits.
    // A personal launch does not hold explicit loads or another host planet.
    if (!g_intro_planet.empty()) {
        if (mode == modes::kSpace && (ctx == 1 || ctx == 2)) {
            if (g_intro_planet == modes::current_world_name()) creations::finish_local_space_intro();
            g_intro_planet.clear();
        } else if (mode == modes::kMenu)
            g_intro_planet.clear();
        else if (g_local_intro && g_via_menu.on && g_via_menu.share &&
                 g_via_menu.planet == g_intro_planet && modes::current_world_name() == g_intro_planet &&
                 (mode == modes::kSpace || (mode == modes::kCiv && g_host_stage && g_host_stage() == modes::kSpace)))
            return;
    }
    if (!g_via_menu.on)
        return;
    // other modes (an adventure, an editor, before the first menu): load from there as before, but
    // outside the frame; a load under way (kLoad) ends in a stage, which is left first
    bool other = mode != modes::kMenu && mode != modes::kLoad && !in_stage(mode);
    // BUG-0157: an editor that opened after the load was queued (the player's own, or the own
    // editor after a vote): loading under an open editor crashed the game (see finish). The
    // received world waits like one that arrives in the editor: 2 s after the editor is left.
    if (g_editor_load_fix && (mode == modes::kEditor || mode == modes::kEdit || g_editor_hold)) {
        g_deferred = Deferred{true, g_via_menu.slot, g_via_menu.planet, g_via_menu.share ? g_via_menu.host : "", 0};
        g_via_menu = ViaMenu{};
        g_loads_held++;
        H->log(M, SK_INFO, "world: an editor opened before the load of %s: it waits until the editor is left",
               g_deferred.planet.c_str());
        return;
    }
    if (mode == modes::kMenu || other) {
        // the galaxy menu reads the stars of its slot and builds the planets it shows when it opens
        // (terrain spheres that draw their textures in render jobs over many frames): a load from
        // inside Present disposed spheres whose jobs the render frame had already taken, and they
        // were drawn without terrain (docs/re/space.md 8.3). Let the menu settle first.
        if (!other && now - g_menu_since < kMenuSettle)
            return;
        if (!other && galaxy_menu::stage_screen_holds_load(now)) // BUG-9350: Choose A Stage closed first
            return;
        // upstream BUG-1537 (BUG-9384): wait while the window is minimized or the D3D9 device is lost / settling
        if (const char* why = device_load_blocker(now)) {
            g_via_menu.since = now; // keep the load alive while waiting for the player to restore the window
            if (!g_via_menu.dev_wait_told) {
                g_via_menu.dev_wait_told = true;
                g_device_load_waits++;
                H->log(M, SK_INFO, "world: delaying the load of %s: %s (upstream BUG-1537)", g_via_menu.planet.c_str(), why);
                g_feed("Waiting for the game window and graphics before loading the world.");
            }
            return;
        }
        // switching the save folder and starting the load reads files and builds UI: outside the
        // frame (this tick runs inside Present)
        static ViaMenu v;
        v = g_via_menu;
        g_via_menu = ViaMenu{};
        g_menu_since = 0; // a newer request settles again (the mode switches to the load later)
        g_menu_load_posted = now; // BUG-9240
        g_menu_load_file = v.planet; // (BUG-9268)
        H->log(M, SK_INFO, "world: loading from %s %.1f s after the request", other ? modes::mode_name(mode) : "the galaxy menu",
               now - v.since);
        H->run_outside_frame(
            [](void*) {
                std::string err;
                if (!load_now(v.slot, v.planet, err)) {
                    if (v.share) launch_load_failed(v.slot);
                    g_feed("the world could not be loaded: " + err);
                }
            },
            nullptr);
        return;
    }
    if (in_stage(mode) && !g_via_menu.posted) {
        // a stage runs (also after a load that was under way when the request came): leave it
        // (once: a second quit message could arrive in the menu). Not before the stage has been
        // playable for a few seconds: the game is in the stage mode at once while its loading screen
        // runs, and the stage sets itself up after that (tribe: 0xCD78E0 points an object of the
        // simulator, [0x167FAAC], at the tribe); a guest in a 4-player churn faulted there with that
        // object null (0xB12D32, data 0x2B4; not reproduced: docs/re/space.md 8.3)
        // (a stage without anything to control for the co-op adapter is left after 20 s)
        bool settled = g_playable_since ? now - g_playable_since >= kStageSettle : now - g_stage_since >= 20.0;
        if (!settled)
            return;
        std::string err;
        if (!post_quit_to_menu(err)) {
            if (g_via_menu.share) launch_load_failed(g_via_menu.slot);
            g_via_menu = ViaMenu{};
            g_feed("the world could not be loaded: " + err);
            return;
        }
        g_via_menu.posted = now;
        H->log(M, SK_INFO, "world: leaving the stage to the galaxy menu before loading %s", g_via_menu.planet.c_str());
        return;
    }
    if (now - g_via_menu.since > 60.0) {
        if (g_via_menu.share) launch_load_failed(g_via_menu.slot);
        g_via_menu = ViaMenu{};
        game::stage_leave_cancel(); // BUG-0264: the stage stays, its avatar too
        H->log(M, SK_WARN, "world: the game did not go to the galaxy menu, load cancelled");
        g_feed("the world could not be loaded: the game did not go to the galaxy menu");
    }
}


// a received world waits while the player is in an editor; loaded 2 s after it is back in a stage
static void deferred_tick()
{
    if (!g_deferred.on)
        return;
    uint32_t mode = game::mode_id();
    double now = H->time_seconds();
    if (mode == modes::kEditor || mode == modes::kEdit || mode == modes::kLoad || g_editor_hold) {
        g_deferred.back_since = 0;
        return;
    }
    if (!g_deferred.back_since) {
        g_deferred.back_since = now;
        return;
    }
    if (now - g_deferred.back_since < 2.0)
        return;
    Deferred d = g_deferred;
    g_deferred = Deferred{};
    std::string err;
    std::string what = d.host.empty() ? "the save" : "the world of " + d.host;
    if (load_slot(d.slot, d.planet, err, d.host))
        g_feed("loading " + what + "...");
    else
        g_feed(what + " could not be loaded: " + err);
}

static void drop_share_loads()
{
    unsigned n = 0;
    if (g_deferred.on && !g_deferred.host.empty()) {
        g_deferred = Deferred{};
        n++;
    }
    if (g_via_menu.on && g_via_menu.share) {
        g_via_menu = ViaMenu{};
        n++;
    }
    if (g_in.active || !g_in.files.empty()) {
        g_in = In{};
        n++;
    }
    if (n) {
        g_loads_dropped += n;
        H->log(M, SK_INFO, "world: the session ended: %u queued world load(s) / transfer(s) dropped", n);
    }
}

bool load_queued() { return g_editor_load_fix && (g_via_menu.on || g_deferred.on); }
// BUG-9240: a menu load was just started (posted outside the frame): load_queued() is already false then, but the
// game has not switched to the load yet; anything else started in this window raced it (a guest's pregame editor
// opened in the same frame as the host's world and crashed in the editor's return, 2026-11-16)
bool load_starting()
{
    if (!g_load_start_fix) return false;
    const uint32_t m = game::mode_id();
    return H->time_seconds() - g_menu_load_posted < 15 && (m == modes::kMenu || m == modes::kLoad || m == 0);
}

std::string menu_load_planet()
{
    if (g_via_menu.on)
        return g_via_menu.planet;
    const uint32_t m = game::mode_id();
    if (H->time_seconds() - g_menu_load_posted < 15 && (m == modes::kMenu || m == modes::kLoad || m == 0))
        return g_menu_load_file;
    return "";
}

bool local_intro_running()
{
    return g_local_intro && !g_intro_planet.empty() && modes::current_world_name() == g_intro_planet;
}

bool incoming(float& fraction)
{
    if (!g_in.active) return false;
    fraction = g_in.offer.total_size ? std::min(1.f, (float)g_in.received / (float)g_in.offer.total_size) : 0.f;
    return true;
}

static void guest_launch_tick(net::Session& s);

void guest_tick(net::Session& s)
{
    guest_launch_tick(s);
    if (g_wait_resume.receipt) {
        int food = 0;
        if (!s.connected() || GetTickCount64() >= g_wait_resume_until) {
            g_wait_resume = {};
        } else if (game::mode_id() == modes::kCell && g_playing && g_playing() &&
                   game::stage_epoch(modes::kCell) != g_wait_resume.epoch &&
                   _wcsicmp(current_db_dir(false).c_str(), g_wait_resume.slot.c_str()) == 0 &&
                   cellsync::food_total(food)) {
            g_guest_resume = std::move(g_wait_resume);
            g_wait_resume = {};
            g_guest_resume.world = modes::current_world();
            g_guest_resume.epoch = game::stage_epoch(modes::kCell);
            g_guest_resume.food = food;
        }
    }
    intro_in_stage_tick();
    via_menu_tick();
    menu_intro_tick();
    menu_splash_tick();
    deferred_tick();
    box_tick();
    resave_tick(); // upstream BUG-1413
}

static uint64_t checkpoint_planet_write(const CheckpointReload& request)
{
    WIN32_FILE_ATTRIBUTE_DATA data{};
    auto path = request.slot + L"\\" + widen(request.planet);
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data) ||
        (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || (!data.nFileSizeHigh && !data.nFileSizeLow)) return 0;
    return ((uint64_t)data.ftLastWriteTime.dwHighDateTime << 32) | data.ftLastWriteTime.dwLowDateTime;
}

// Keep the host's first confirmed Space-ready Civilization outside the live
// galaxy. The same roster and planet identify it after native slot rotation.
static std::wstring launch_archive(const std::string& planet, const founders::Roster& pair)
{
    wchar_t key[64];
    swprintf(key, 64, L"%08X-%08X-%08X-%08X-%08X",
             net::crc32_update(0, (const uint8_t*)planet.data(), planet.size()),
             pair.home().species, pair.guest().species, pair.home().faction, pair.guest().faction);
    auto games = games_dir();
    return games.empty() ? L"" : games + L"-sporecoop-launch\\" + key;
}

enum class LaunchMessage : uint8_t { Offer, Request, Continue, Ready, Cancel };
struct LaunchOffer {
    uint32_t join = 0;
    std::string planet;
    founders::Roster pair;
    LaunchMessage phase = LaunchMessage::Offer;
    uint64_t since = 0;
    uint32_t checksum = 0;
    std::wstring received_slot;
};
static std::map<uint8_t,LaunchOffer> g_host_launch;
static LaunchOffer g_guest_launch;

static void launch_load_failed(const std::wstring& slot)
{
    if (g_guest_launch.join && slot == g_guest_launch.received_slot)
        g_guest_launch.phase = LaunchMessage::Cancel;
}

static void reset_launch_offers()
{
    g_host_launch.clear();
    g_guest_launch = {};
}

static bool reply_launch(net::Session& s, uint8_t peer, LaunchMessage phase, uint32_t join)
{
    net::Writer w;
    w.u8((uint8_t)phase);
    w.u32(join);
    return s.send_reliable_to(peer, net::MSG_SPACE_LAUNCH, w);
}

// BUG-9187: the launch offer carried seats 0 and 1 (species, nation) and the guest compared it with its whole saved
// roster, player identities included: a CIV2 roster (identities) or a third founder never matched, so a guest never
// took the host's Civ victory as its own. The offer now carries every founded seat and the guest compares the seats
// only. Off: two seats, the whole roster compared.
static bool g_launch_all_seats = true;
COOP_FIX("space.launch_all_seats", "BUG-9187", g_launch_all_seats,
         "space: the launch offer carries every founder seat and matches them without player identities");

static bool matching_launch_world(const LaunchOffer& offer)
{
    if (offer.planet != modes::current_world_name()) return false;
    founders::Roster local;
    if (!founders::read(current_game_key(),local,founders::Stage::Civilization)) return false;
    return g_launch_all_seats ? local.same_seats(offer.pair) : local == offer.pair;
}

bool offer_launch(net::Session& s, uint8_t peer, uint32_t join)
{
    if (!g_local_intro || game::mode_id() != modes::kSpace || !join ||
        !(s.peer_caps(peer) & net::CAP_PERSONAL_LAUNCH)) return false;
    auto& offer = g_host_launch[peer];
    std::string planet = modes::current_world_name();
    if (offer.join == join && offer.planet == planet)
        return offer.phase != LaunchMessage::Continue;
    offer = {join,planet,{},LaunchMessage::Continue,GetTickCount64()};
    if (!is_planet_file(planet) || !founders::read(current_game_key(),offer.pair,founders::Stage::Civilization))
        return false;
    auto slot = launch_archive(planet,offer.pair);
    if (slot.empty() || !checkpoint_checksum(slot,offer.checksum)) return false;
    net::Writer w;
    w.u8((uint8_t)LaunchMessage::Offer);
    w.u32(join);
    w.str8(planet);
    w.u32(offer.checksum);
    const size_t seats = g_launch_all_seats ? std::max<size_t>(2, offer.pair.seats()) : 2;
    for (size_t i = 0; i < seats; ++i) { // seats 2.. after the two older guests read (BUG-9187)
        w.u32(offer.pair.entries[i].species);
        w.u32(offer.pair.entries[i].faction);
    }
    if (!s.send_reliable_to(peer,net::MSG_SPACE_LAUNCH,w)) return false;
    offer.phase = LaunchMessage::Offer;
    return true;
}

void on_launch_message(net::Session& s, uint8_t from, net::Reader& r)
{
    auto kind = (LaunchMessage)r.u8();
    auto join = r.u32();
    if (!r.ok() || !join) return;
    if (s.role() == net::Role::Client && from == 0) {
        if (kind == LaunchMessage::Cancel && join == g_guest_launch.join) {
            g_guest_launch = {};
            g_feed("The host could not read your Civilization checkpoint. Reconnect after the host checks the save.");
            return;
        }
        if (kind != LaunchMessage::Offer) return;
        LaunchOffer offered;
        offered.join = join;
        offered.planet = r.str8();
        offered.checksum = r.u32();
        for (size_t i = 0; i < offered.pair.entries.size() && (i < 2 || r.left() >= 8); ++i) {
            offered.pair.entries[i].species = r.u32();
            offered.pair.entries[i].faction = r.u32();
        }
        if (!r.ok() || r.left() || !safe_rel(offered.planet) || !is_planet_file(offered.planet)) return;
        auto mode = game::mode_id();
        bool local_intro = (mode == modes::kSpace || (mode == modes::kCiv && civ::founder_space_ready())) &&
                           matching_launch_world(offered);
        bool need = g_local_intro && g_auto_load && !local_intro &&
                    creations::needs_launch_checkpoint(offered.planet, offered.pair);
        g_guest_launch = need ? offered : LaunchOffer{};
        reply_launch(s,0,need ? LaunchMessage::Request : LaunchMessage::Continue,join);
        if (need) g_feed("Loading your Civilization victory so you can design your spacecraft.");
        return;
    }
    if (s.role() != net::Role::Host || !from || r.left()) return;
    auto it = g_host_launch.find(from);
    if (it == g_host_launch.end() || it->second.join != join) return;
    auto& offer = it->second;
    if (kind == LaunchMessage::Cancel && offer.phase == LaunchMessage::Request) {
        offer.phase = kind;
        g_feed("Your partner could not load the Civilization checkpoint. Their current game is still available.");
        return;
    }
    if (kind == LaunchMessage::Ready && offer.phase == LaunchMessage::Request) {
        offer.phase = LaunchMessage::Continue;
        return;
    }
    if (offer.phase != LaunchMessage::Offer) return;
    if (kind == LaunchMessage::Continue) { offer.phase = kind; return; }
    if (kind != LaunchMessage::Request) return;
    std::string err;
    auto slot = launch_archive(offer.planet,offer.pair);
    if (game::mode_id() == modes::kSpace && matching_launch_world(offer) &&
        !slot.empty() && queue_slot(from,slot,offer.planet,true,err)) {
        offer.phase = kind;
        H->log(M, SK_INFO, "world: player %u requested retained launch %s (join %u)", from,offer.planet.c_str(),join);
    } else {
        offer.phase = LaunchMessage::Cancel;
        reply_launch(s,from,LaunchMessage::Cancel,join);
        g_feed("Could not send the saved Civilization launch: " + err);
    }
}

static void guest_launch_tick(net::Session& s)
{
    if (g_guest_launch.join && g_guest_launch.phase == LaunchMessage::Cancel) {
        if (reply_launch(s,0,LaunchMessage::Cancel,g_guest_launch.join)) {
            g_guest_launch = {};
            g_feed("Civilization recovery stopped. Reconnect after resolving the reported load error.");
        }
        return;
    }
    if (g_guest_launch.received_slot.empty() || game::mode_id() != modes::kCiv) return;
    uint64_t now = GetTickCount64();
    if (now < g_guest_launch.since) return;
    g_guest_launch.since = now + 500;
    if (_wcsicmp(current_db_dir(false).c_str(),g_guest_launch.received_slot.c_str()) ||
        !civ::founder_space_ready() || !matching_launch_world(g_guest_launch)) return;
    if (reply_launch(s,0,LaunchMessage::Ready,g_guest_launch.join)) {
        begin_local_space_intro();
        g_guest_launch = {};
        if (creations::schedule_training_restart())
            g_feed("Open Civilization History and confirm your saved spacecraft to restart flight training with your captain.");
        else g_feed("Open Civilization History to design your spacecraft and start your own flight tutorial.");
    }
}

static void retain_launch_tick(net::Session& session)
{
    static CheckpointReload request;
    static std::string retained;
    static uint64_t next_check;
    if (!g_local_intro || session.role() != net::Role::Host || game::mode_id() != modes::kCiv) {
        request = {};
        retained.clear();
        return;
    }
    uint64_t now = GetTickCount64();
    if (now < next_check) return;
    next_check = now + 1000;
    std::string key = current_game_key();
    if (key.empty() || retained == key || !civ::founder_space_ready() || load_queued()) return;
    founders::Roster pair;
    if (!founders::read(key, pair, founders::Stage::Civilization)) return;
    std::string planet = modes::current_world_name();
    auto archive = launch_archive(planet, pair);
    if (archive.empty()) return;
    if (dir_has(archive, L"sporecoop.txt")) { retained = key; request = {}; return; }
    if (request.key != key || now > request.requested + 30000) {
        if (save_busy() || save_pending() || cinematic_playing() || time_paused()) return;
        CheckpointReload pending;
        pending.slot = current_db_dir(false);
        pending.planet = planet;
        pending.key = key;
        pending.previous_write = checkpoint_planet_write(pending);
        std::string err;
        if (pending.slot.empty() || !save_game(err)) return;
        pending.requested = now;
        request = std::move(pending);
        return;
    }
    auto wrote = checkpoint_planet_write(request);
    if (request.latest_write != wrote) {
        request.latest_write = wrote;
        request.stable_since = now;
    }
    if (wrote <= request.previous_write || now < request.stable_since + 1500 ||
        g_box_seen_at < request.requested || save_busy()) return;
    std::vector<File> files;
    uint32_t bytes = 0;
    std::string err;
    (void)bytes;
    if (slotfs::collect(request.slot, files, err) && creations::archive_world_designs(files, err)) {
        std::sort(files.begin(), files.end(), [](const File& a, const File& b){ return a.rel < b.rel; });
        std::vector<const File*> views;
        uint32_t crc = 0;
        for (const auto& f : files) {
            views.push_back(&f);
            crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
            crc = net::crc32_update(crc, f.data.data(), f.data.size());
        }
        auto parent = archive.substr(0,archive.find_last_of(L'\\'));
        if (!CreateDirectoryW(parent.c_str(), nullptr) && GetLastError() != ERROR_ALREADY_EXISTS)
            err = "cannot create the launch archive directory";
        else if (checkpoint_planet_write(request) != wrote)
            err = "the native victory save changed during capture";
        else if (slotfs::write(archive, views, "launch", planet, crc, err)) {
            retained = key;
            H->log(M, SK_INFO, "world: retained Space-ready Civilization %s (%u files, %u bytes, %08X)",
                   planet.c_str(), (unsigned)views.size(), bytes, crc);
        }
    }
    if (!err.empty()) {
        H->log(M, SK_WARN, "world: could not keep the launch checkpoint: %s", err.c_str());
        next_check = now + 15000;
    }
    request = {};
}

struct CampaignSetup {
    net::Session* host = nullptr;
    founders::CampaignRules requested;
    std::wstring menu_slot;
    std::set<std::wstring> existing_planets;
    std::string checked, status;
    uint32_t checked_mode = 0;
    std::string joined_world;
    uint8_t joined_floor = 1;
    uint64_t next_check = 0;
    uint8_t seat_floor = 0; // 6E B (alpha): a galaxy planet's saved slots are raised to its player count (0 none)
};
static CampaignSetup g_campaign_setup;
// A guest may still be flying its personal ship in a different local slot.
struct RemoteCampaignRules {
    uint32_t world = 0, mode = 0;
    founders::CampaignRules rules;
};
static RemoteCampaignRules g_remote_rules;
// A fresh native named planet load qualifies a Space request. Opening the lobby,
// leaving an adventure or visiting a planet never supplies this event.
static std::string g_loaded_campaign;
static uint32_t g_rules_mode;
static std::string g_rules_key;
static founders::CampaignRules g_rules_value{1,0};
void invalidate_campaign_rules() { g_rules_key.clear(); }
static void reset_campaign_setup() { g_campaign_setup = {}; g_remote_rules = {}; invalidate_campaign_rules(); }

static std::wstring lowercase(std::wstring name)
{
    for (auto& ch : name) ch = towlower(ch);
    return name;
}

static bool g_party_difficulty = true;
COOP_FIX("creature.party_difficulty", "BUG-9266", g_party_difficulty,
         "galaxy planet: difficulty scales with the party involved (its players on the planet), not the planet's seats: "
         "Creature hits, bites, hunger and awards; Cell bites and meals; Tribe and Civ fights and takeovers");
bool party_difficulty() { return g_party_difficulty && parties::galaxy(); }
// a galaxy planet's rules for a party: a save that is no Lineages campaign (the legacy {1, 0}: no extras at all) plays
// at the standard 100% too, so a party of 2 meets the same difficulty on every planet (2026-11-19)
static founders::CampaignRules party_base()
{
    auto r = rules_for_current();
    if (r.model == 0 && r.difficulty_percent == 0)
        r = founders::CampaignRules{1, 100, 15, 5, 250, 5, 1};
    return r;
}
founders::CampaignRules rules_for_player(int session_id)
{
    if (session_id < 0 || session_id > 255 || !party_difficulty())
        return rules_for_current();
    auto r = party_base();
    r.seats = (uint8_t)std::clamp(parties::party_size((uint8_t)session_id), 1u, 255u);
    return r;
}
founders::CampaignRules rules_for_largest_party()
{
    auto r = party_difficulty() ? party_base() : rules_for_current();
    if (party_difficulty())
        r.seats = (uint8_t)std::clamp(parties::largest_party(), 1u, 255u);
    return r;
}
founders::CampaignRules rules_for_me()
{
    auto r = party_difficulty() ? party_base() : rules_for_current();
    if (party_difficulty())
        r.seats = (uint8_t)std::clamp((unsigned)parties::my_party().size(), 1u, 255u);
    return r;
}

founders::CampaignRules rules_for_current()
{
    if (g_remote_rules.world && g_remote_rules.world == modes::current_world() &&
        g_remote_rules.mode == game::mode_id()) return g_remote_rules.rules;
    auto key = current_game_key();
    if (key.empty()) return {1,0};
    const auto mode = game::mode_id();
    if (key != g_rules_key || mode != g_rules_mode) {
        g_rules_value = {1,0}; // preserve a legacy save
        founders::SeatPlan plan;
        auto state = founders::read_rules(key,g_rules_value,&plan);
        const uint8_t stage = uint8_t(stage_epoch::index_of(mode)+1);
        g_rules_value.seats = plan.seats_in(stage,g_rules_value.seats);
        g_rules_mode = mode;
        const auto& setup = g_campaign_setup;
        // Encounter creation can run before the first world tick of the new stage.
        if (setup.host && setup.host->role() == net::Role::Host && plan.due(stage,g_loaded_campaign == key)) {
            uint8_t floor = setup.joined_world == key ? setup.joined_floor : plan.protected_seats;
            for (const auto& player : setup.host->players()) floor = std::max(floor,uint8_t(player.id + 1));
            if (plan.next_seats >= floor) g_rules_value.seats = plan.next_seats;
        }
        if (state == founders::RulesFile::Missing && !setup.menu_slot.empty() &&
            current_db_dir(true) == setup.menu_slot &&
            !setup.existing_planets.count(lowercase(widen(modes::current_world_name()))))
            g_rules_value = setup.requested; // the new disc's first native save is still pending
        g_rules_key = key;
    }
    return g_rules_value;
}

bool host_campaign()
{
    return g_remote_rules.world && g_remote_rules.world == modes::current_world() && g_remote_rules.mode == game::mode_id();
}

void receive_campaign_rules(const net::Session& session, uint8_t from, net::Reader& r)
{
    if (session.role() != net::Role::Client || from != 0) return;
    RemoteCampaignRules next;
    next.world = r.u32();
    next.mode = r.u32();
    next.rules = {r.u8(),r.u16(),r.u16(),r.u16(),r.u16(),r.u16()};
    next.rules.model = r.u8(); // BUG-9100
    if (!r.ok() || r.left() || !next.world || !in_stage(next.mode) ||
        !next.rules.seats || next.rules.seats > founders::kSeatCeiling || next.rules.model > 1) return; // (6E B)
    g_remote_rules = next;
}

static void send_campaign_rules(net::Session& session, const founders::CampaignRules& rules)
{
    if (session.players().size() < 2) return;
    net::Writer w;
    w.u32(modes::current_world());
    w.u32(game::mode_id());
    w.u8(rules.seats);
    w.u16(rules.difficulty_percent);
    w.u16(rules.extra_health_percent);
    w.u16(rules.extra_damage_percent);
    w.u16(rules.extra_hunger_basis_points);
    w.u16(rules.extra_takeover_percent);
    w.u8(rules.model);
    session.broadcast_reliable(net::MSG_CAMPAIGN_RULES,w);
}

void native_campaign_loaded(const std::string& key)
{
    g_loaded_campaign = key;
    invalidate_campaign_rules();
    g_campaign_setup.checked.clear();
}

// BUG-9143: a loaded save with fewer player slots than players connected gets more (owner 2026-11-12, "2A")
static bool g_slots_on_load_fix = true;
COOP_FIX("core.slots_on_load", "BUG-9143", g_slots_on_load_fix,
         "a save loaded with fewer player slots than players connected gets more slots (off: the session ends)");
static bool apply_saved_rules(net::Session& session, const std::string& key, std::string& error)
{
    founders::CampaignRules rules;
    founders::SeatPlan plan;
    const uint8_t stage = uint8_t(stage_epoch::index_of(game::mode_id()) + 1);
    switch (founders::read_rules(key,rules,&plan)) {
    case founders::RulesFile::Missing:
        session.seat_limit = net::kMaxPlayers;
        g_campaign_setup.status.clear();
        return true;
    case founders::RulesFile::Unreadable:
        error = "Cannot read this planet's player slots. Restore its campaign settings before hosting it.";
        return false;
    case founders::RulesFile::Saved: {
        // BUG-9143 (owner 2026-11-12, "2A"): a save with fewer player slots than the players connected gets more slots
        // (difficulty up), told in the chat; before, the whole session ended. Space keeps its next-load rule, and off
        // (`coop.fix core.slots_on_load off`) the session ends as before.
        uint8_t needed = 0;
        for (const auto& p : session.players()) needed = std::max<uint8_t>(needed, uint8_t(p.id + 1));
        const uint8_t had = plan.seats_in(stage,rules.seats);
        const bool to_floor = g_campaign_setup.seat_floor > needed && g_campaign_setup.seat_floor > had; // (6E B)
        if (to_floor)
            needed = g_campaign_setup.seat_floor;
        std::string raise_error;
        if (needed > had && g_slots_on_load_fix && session.role() == net::Role::Host && stage >= 1 && stage <= 4 &&
            needed <= founders::kSeatCeiling && founders::raise_seats(key,needed,stage,raise_error) &&
            founders::read_rules(key,rules,&plan) == founders::RulesFile::Saved) {
            g_feed(to_floor ? "This planet takes " + std::to_string(needed) + " players now (it had " +
                                  std::to_string(had) + " slots)."
                            : "This save had " + std::to_string(had) + " player slot(s): raised to " + std::to_string(needed) +
                                  " so everyone stays (difficulty rises with them).");
        }
        for (const auto& p : session.players()) {
            if (p.id >= plan.seats_in(stage,rules.seats)) {
                error = "This save has fewer player slots than players connected. Rehost from this planet.";
                return false;
            }
        }
    }
        rules.seats = plan.seats_in(stage,rules.seats);
        if (stage && session.role() == net::Role::Host) {
            uint8_t occupied = g_campaign_setup.joined_world == key ? g_campaign_setup.joined_floor : 1;
            for (const auto& player : session.players())
                occupied = std::max(occupied,uint8_t(player.id + 1));
            if (!founders::update_seats(key,occupied,stage,g_loaded_campaign == key,rules,plan,error))
                return false;
            g_campaign_setup.joined_world.clear();
            g_campaign_setup.joined_floor = 1;
            if (g_loaded_campaign == key) g_loaded_campaign.clear();
            send_campaign_rules(session,rules);
            invalidate_campaign_rules();
        }
        session.seat_limit = rules.seats;
        g_campaign_setup.status = "Player slots: " + std::to_string(rules.seats) +
            ", difficulty scaling " + std::to_string(rules.difficulty_percent) + "%" +
            ", city takeover effort " + std::to_string(rules.takeover_percent()) + "%";
        if (plan.next_seats)
            g_campaign_setup.status += ", queued " + std::to_string(plan.next_seats) +
                (plan.queued_stage == 5 ? " on next Space load" : " for next stage");
        return true;
    }
    return false;
}

bool setup_campaign(net::Session& session, const founders::CampaignRules& requested, std::string& error,
                    unsigned seat_floor)
{
    reset_campaign_setup();
    g_campaign_setup.host = &session;
    g_campaign_setup.requested = requested;
    g_campaign_setup.seat_floor = (uint8_t)std::min<unsigned>(seat_floor, founders::kSeatCeiling);
    session.seat_limit = net::kMaxPlayers;
    if (game::mode_id() != modes::kMenu) return apply_saved_rules(session,current_game_key(),error);
    auto slot = current_db_dir(false);
    if (slot.empty()) { error = "Wait for the galaxy menu before setting up a new campaign."; return false; }
    // Snapshot the native galaxy's named planets before any new game starts.
    // Loading any existing disc or changing to a different slot cannot enroll
    // an old save as a new campaign.
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((slot + L"\\*.spo").c_str(),&fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
                g_campaign_setup.existing_planets.insert(lowercase(fd.cFileName));
        } while (FindNextFileW(h,&fd));
        const auto last = GetLastError();
        FindClose(h);
        if (last != ERROR_NO_MORE_FILES) { error = "Could not read the galaxy's existing planets."; return false; }
    } else if (GetLastError() != ERROR_FILE_NOT_FOUND) {
        error = "Could not read the galaxy's existing planets.";
        return false;
    }
    g_campaign_setup.menu_slot = lowercase(slot);
    session.seat_limit = requested.seats;
    g_campaign_setup.status = "New campaign: " + std::to_string(requested.seats) + " player slot(s).";
    return true;
}

static void campaign_setup_tick(net::Session& session)
{
    auto& setup = g_campaign_setup;
    const auto now = GetTickCount64();
    if (session.role() != net::Role::Host || now < setup.next_check) return;
    setup.next_check = now + 1000;
    if (!in_stage(game::mode_id())) return;
    const auto planet = modes::current_world_name();
    if (!is_planet_file(planet)) return;
    const auto path = current_db_dir(true), file = lowercase(widen(planet));
    if (path.empty() || !dir_has(path,file)) return; // wait for the first real save
    const auto key = narrow(path + L"\\" + file);
    if (setup.checked == key && setup.checked_mode == game::mode_id()) return;
    std::string error;
    if (path == setup.menu_slot && !setup.existing_planets.count(file)) {
        if (!founders::reserve(key,setup.requested,error)) {
            if (setup.status != error) g_feed(error);
            setup.status = error;
            return;
        }
        setup.existing_planets.insert(file);
        invalidate_campaign_rules();
    }
    if (!apply_saved_rules(session,key,error)) {
        g_feed(error);
        session.leave(error.c_str());
        return;
    }
    setup.checked = key;
    setup.checked_mode = game::mode_id();
}

void campaign_guest_joined(net::Session& session)
{
    if (session.role() != net::Role::Host) return;
    g_campaign_setup.checked.clear();
    g_campaign_setup.next_check = 0;
    // The join callback is inside HELLO processing. Defer any failure/leave
    // until the world tick so the network layer can finish using that peer.
    const auto key = current_game_key();
    if (key.empty() || !in_stage(game::mode_id())) return;
    auto& setup = g_campaign_setup;
    if (setup.joined_world != key) setup.joined_floor = 1;
    setup.joined_world = key;
    for (const auto& player : session.players())
        setup.joined_floor = std::max(setup.joined_floor,uint8_t(player.id + 1));
}

bool change_seats(net::Session& session, unsigned seats, std::string& message)
{
    if (session.role() != net::Role::Host || !in_stage(game::mode_id())) {
        message = "Only the host of an open campaign can change its player slots.";
        return false;
    }
    const auto key = current_game_key();
    const auto stage = uint8_t(stage_epoch::index_of(game::mode_id()) + 1);
    for (const auto& p : session.players()) {
        if (p.id >= seats) { message = "A connected player needs one of those slots."; return false; }
    }
    if (seats < 1 || seats > founders::kSeatCeiling || !founders::queue_seats(key,uint8_t(seats),stage,message)) return false;
    g_loaded_campaign.clear(); // a load before the host's request cannot activate it
    if (!apply_saved_rules(session,key,message)) return false;
    message = g_campaign_setup.status;
    return true;
}

// Owner decision 2026-11-12 (founders::raise_now): more seats in this stage at once. apply_saved_rules then raises the
// session's seat limit (a late joiner past the old count is admitted), sends the rules to the guests and drops the
// cached rules, so every difficulty extra reads the new count from the next call of rules_for_current().
bool raise_seats_now(net::Session& session, unsigned seats, std::string& message)
{
    const auto stage = uint8_t(stage_epoch::index_of(game::mode_id()) + 1);
    if (session.role() != net::Role::Host || !in_stage(game::mode_id()) || stage > 4) {
        message = "Only the host of an open campaign in Cell, Creature, Tribal or Civilization can add slots now.";
        return false;
    }
    if (seats < 1 || seats > founders::kSeatCeiling || !founders::raise_seats(current_game_key(),uint8_t(seats),stage,message)) return false;
    if (!apply_saved_rules(session,current_game_key(),message)) return false;
    message = g_campaign_setup.status + " (applied now)";
    return true;
}

bool set_seats(net::Session& session, unsigned seats, std::string& message)
{
    const auto stage = uint8_t(stage_epoch::index_of(game::mode_id()) + 1);
    if (session.role() == net::Role::Host && in_stage(game::mode_id()) && stage <= 4 && seats <= founders::kSeatCeiling &&
        seats > rules_for_current().seats)
        return raise_seats_now(session,seats,message);
    return change_seats(session,seats,message);
}

bool checkpoint_reload(std::string& err)
{
    if (g_checkpoint_reload.requested || game::mode_id() != modes::kTribe || load_queued() || save_busy()) {
        err = "Wait for the current save or stage change before rebuilding.";
        return false;
    }
    CheckpointReload request;
    bool missing = false;
    request.slot = current_slot(request.planet, missing);
    request.key = current_game_key();
    if (request.slot.empty() || request.key.empty() || missing) {
        err = "Save this Tribal campaign before rebuilding.";
        return false;
    }
    request.previous_write = checkpoint_planet_write(request);
    if (!save_game(err)) return false;
    request.requested = GetTickCount64();
    g_checkpoint_reload = std::move(request);
    return true;
}

static void checkpoint_reload_tick(net::Session& s)
{
    auto& request = g_checkpoint_reload;
    if (!request.requested) return;
    uint64_t now = GetTickCount64();
    if (game::mode_id() != modes::kTribe || request.key != current_game_key()) {
        request = {};
        if (g_feed) g_feed("Rebuild reload cancelled because the active world changed.");
        return;
    }
    uint64_t wrote = checkpoint_planet_write(request);
    if (wrote != request.latest_write) {
        request.latest_write = wrote;
        request.stable_since = now;
    }
    // Never reload the old file merely because a timeout elapsed. Require
    // positive write evidence and a quiet interval after the last write.
    if (wrote <= request.previous_write || now < request.stable_since + 1500 || save_busy()) {
        if (now > request.requested + 30000) {
            request = {};
            if (g_feed) g_feed("Rebuild reload stopped: the new save was not confirmed. The current world remains open.");
        }
        return;
    }
    std::string error;
    for (const auto& player : s.players()) {
        if (player.id && !share_now(player.id, error)) {
            request = {};
            if (g_feed) g_feed("Rebuild world transfer failed: " + error);
            return;
        }
    }
    auto completed = std::move(request);
    request = {};
    if (!load_slot(completed.slot, completed.planet, error) && g_feed)
        g_feed("Rebuild reload failed: " + error);
}

// BUG-9304 (owner, Live 67-dev: "Autosave isn't seamless still"): the campaign autosave was the pause menu's Save (a
// 1 s game-time pause, the busy cursor, the "game saved" box the mod clicks; the guests pause with the host, BUG-9260).
// It is Spore's silent save now (silent_save, alpha 520ace7b): no pause, no cursor, no box, only the write; confirmed
// by a newer file in the slot. Shares and checkpoint reloads keep the pause-menu save (they wait for its box). Off: the
// pause-menu save for the autosave too (0.7.14.1).
static bool g_silent_autosave_fix = true;
COOP_FIX("world.silent_autosave", "BUG-9304", g_silent_autosave_fix,
         "world: the campaign autosave is Spore's silent save (no pause, no busy cursor, no game saved box)");

static void autosave_tick(net::Session& s)
{
    if (!g_autosave_enabled || !s.connected() || !g_playing || !g_playing()) return;
    const auto world = modes::current_world();
    if (!world) return;
    autosave_world(world);
    const auto now = GetTickCount64();
    if (!g_autosave.since) g_autosave.saved(now);
    if (g_autosave_posted) {
        if ((g_autosave_silent || g_box_seen_at >= g_autosave_posted) && newest_write(g_autosave_slot) > g_autosave_before) {
            g_autosave.saved(now);
            g_autosave_posted = 0;
            if (g_autosave_silent) g_silent_autosaves_confirmed++;
            g_autosave_silent = false;
            if (g_autosave_show_confirmation) {
                g_autosave_show_confirmation = false;
                H->log(M, SK_INFO, "world: campaign autosave confirmed");
                g_feed("Campaign autosaved");
            }
        } else if (now >= g_autosave_posted + 30000) {
            if (g_autosave_silent) { // BUG-9304: nothing written: this world's next autosaves are the pause-menu save
                g_silent_autosave_failed = true;
                g_silent_autosave_fallbacks++;
                H->log(M, SK_WARN, "world: the silent autosave wrote nothing in 30 s: the next one is the pause-menu save");
            }
            g_autosave_silent = false;
            g_autosave_posted = 0;
            g_autosave.event_pending = true;
            g_autosave_retry = now + 15000;
        }
        return;
    }
    if (!g_autosave.due(now) || now < g_autosave_retry || save_busy() || save_pending() ||
        load_queued() || cinematic_playing() || time_paused() || g_checkpoint_reload.requested ||
        (game::mode_id() == modes::kCell && cellsync::rescue_pending()))
        return;
    g_autosave_retry = now + 5000;
    if (current_db_dir(false).empty()) return;
    const bool event = g_autosave.event_pending;
    std::string error;
    if (g_silent_autosave_fix && !g_silent_autosave_failed) {
        // (the bookkeeping save_game does for an autosave, here: the slot's newest write before the silent save)
        const std::wstring slot = current_db_dir(false);
        const uint64_t before = slot.empty() ? 0 : newest_write(slot);
        if (!slot.empty() && silent_save(error)) {
            g_autosave_slot = slot;
            g_autosave_before = before;
            g_autosave_posted = g_silent_at = now;
            g_autosave_silent = true;
            g_autosave_show_confirmation = true;
            g_autosave.event_pending = false;
            g_silent_autosaves++;
            H->log(M, SK_INFO, "world: %s autosave requested (silent save, BUG-9304)", event ? "event" : "interval");
        }
        return;
    }
    if (save_game(error)) {
        g_autosave_show_confirmation = g_autosave_posted != 0;
        H->log(M, SK_INFO, "world: %s autosave requested", event ? "event" : "interval");
    }
}

void tick(net::Session& s)
{
    intro_in_stage_tick();
    via_menu_tick();
    menu_intro_tick();
    menu_splash_tick();
    deferred_tick();
    box_tick();
    resave_tick(); // upstream BUG-1413
    checkpoint_reload_tick(s);
    retain_launch_tick(s);
    campaign_setup_tick(s);
    autosave_tick(s);
    if (g_drop_peer_fix) {
        // BUG-0166: a player who left takes its shares and transfers with it (the host saved for
        // nobody, held its editors up to 15 s and read the slot for a peer that was gone)
        auto players = s.players();
        auto here = [&](uint8_t id) {
            for (auto& pl : players)
                if (pl.id == id)
                    return true;
            return false;
        };
        for (size_t i = 0; i < g_pending.size();)
            if (!here(g_pending[i].peer)) {
                H->log(M, SK_INFO, "world: player %u left: its share is dropped", g_pending[i].peer);
                g_shares_dropped++;
                g_pending.erase(g_pending.begin() + i);
            } else {
                i++;
            }
        for (auto& o : g_out)
            if (!o.done && !here(o.peer))
                o.done = true;
    }
    if (g_land_at && GetTickCount64() >= g_land_at) {
        g_land_at = 0;
        H->log(M, SK_INFO, "world: test: landing after the share save: %s", spacecoop::debug({"land"}).c_str());
    }
    for (size_t i = 0; i < g_pending.size();) {
        auto& p = g_pending[i];
        uint64_t now = GetTickCount64();
        // BUG-9210: a guest whose own nest is about to be made gets the world with it (the nest's share joins this one,
        // share_with), not before: it spawned at the host's nest and reloaded minutes later ("Bringing your nest").
        // 2 minutes at most.
        if (p.need_save && g_share_hold && p.asked && now < p.asked + 120000 && g_share_hold(p.peer, now - p.asked)) {
            if (!p.held) {
                p.held = true;
                H->log(M, SK_INFO, "world: the share for player %u waits for its own nest (BUG-9210)", p.peer);
            }
            ++i;
            continue;
        }
        // BUG-9304 (decision 7M B): the share of the live Creature -> Tribe entry (the host reloads its save after it,
        // BUG-0332) waits up to 20 s while the partners' villages are made (tribe.cpp found_partners), so that one save
        // and one load carry them: no founders' checkpoint reload a minute later
        const bool entry_was_held = p.entry_held;
        p.entry_held = p.need_save && g_reload_due && g_entry_hold && game::mode_id() == modes::kTribe && p.asked &&
                       now < p.asked + 20000 && g_entry_hold(now - p.asked);
        if (p.entry_held) {
            if (!entry_was_held) {
                g_entry_holds++;
                H->log(M, SK_INFO, "world: the share for player %u waits for the partners' villages of the new Tribe stage "
                                   "(BUG-9304, 20 s at most)", p.peer);
            }
            ++i;
            continue;
        }
        if (entry_was_held && p.asked && now >= p.asked + 20000) {
            g_entry_hold_timeouts++;
            H->log(M, SK_WARN, "world: the share for player %u goes out after 20 s without the partners' villages (BUG-9304)",
                   p.peer);
        }
        if (p.need_save && g_one_save_fix) {
            // BUG-0112: a save for another share is posted already and not written yet (2+ guests
            // waiting at a stage change, or a guest that joins during another one's save): this
            // share goes out with it. N saves in one frame (or a second one during the first) may
            // break the slot and left a "game saved" box open on the host.
            bool older = false; // BUG-9166: a save posted before this share was asked for is being written
            for (auto& q : g_pending)
                if (&q != &p && !q.need_save && q.latest && now < q.latest) {
                    if (g_fresh_save_fix && p.asked && q.posted && q.posted < p.asked) {
                        older = true;
                        continue;
                    }
                    p.need_save = false;
                    p.at = q.at;
                    p.latest = q.latest;
                    p.mode = q.mode;
                    p.posted = q.posted;
                    H->log(M, SK_INFO, "world: the share for player %u goes out with the save for player %u",
                           p.peer, q.peer);
                    break;
                }
            if (p.need_save && older) { // one save at a time: this one after it
                if (!p.waited) {
                    H->log(M, SK_INFO, "world: the share for player %u waits for a save of its own (one posted before it was "
                                       "asked for is being written, BUG-9166)", p.peer);
                    p.waited = true;
                }
                i++;
                continue;
            }
        }
        if (p.need_save) { // upstream BUG-1577 (BUG-9384): no share save while the pause menu / a dialog is up
            if (const char* pwhy = share_pause_block_reason()) {
                if (!p.pause_said) {
                    p.pause_said = true;
                    g_pause_share_waits++;
                    H->log(M, SK_INFO, "world: the share save for player %u waits while %s (upstream BUG-1577)", p.peer, pwhy);
                }
                p.next_try = std::max(p.next_try, now + 500);
                i++;
                continue;
            }
            p.pause_said = false;
        }
        if (p.need_save) {
            // a stage that just began (loading screen, setup) is saved once the player controls
            // something, like a share at join (coop.cpp player_join)
            double ts = H->time_seconds();
            double since = g_settle_reset_fix ? g_share_settled_since : g_playable_since;
            if (now >= p.next_try && g_playing && !g_playing()) {
                p.next_try = now + 1000;
            } else if (now >= p.next_try && g_share_settle_fix && in_stage(game::mode_id()) &&
                       (!since || ts - since < kShareSettle)) {
                p.next_try = now + 250; // BUG-0276: the stage just began, the game drops a save now
                g_settle_waits++;
            } else if (now >= p.next_try) {
                std::string why;
                if (save_game(why)) {
                    p.on_planet = false;
                    g_share_saves++;
                    // support log (BUG-0276): how long the stage / place had been settled
                    H->log(M, SK_INFO, "world: saving for the share of player %u (%s, %.1f s in this place)", p.peer,
                           modes::mode_name(game::mode_id()), g_share_settled_since ? ts - g_share_settled_since : -1.0);
                    p.need_save = false;
                    p.at = now + 2500;
                    p.latest = now + 10000;
                    p.posted = now;
                    p.mode = game::mode_id();
                    if (g_land_after_ms >= 0 && p.mode == modes::kSpace) { // tests: the ship lands before the save is written
                        g_land_at = now + (uint64_t)g_land_after_ms;
                        g_land_after_ms = -1;
                    }
                } else {
                    p.next_try = now + g_share_retry_ms;
                    p.on_planet = why.rfind("leave the planet", 0) == 0;
                    if (!p.told)
                        g_feed("a player is waiting for the world: " + why);
                    p.told = true;
                }
            }
            i++;
            continue;
        }
        // the save is complete when its box shows up (box_tick confirms it)
        if (now < p.at || (p.latest && now < p.latest && g_box_seen_at < g_saved_at)) {
            i++;
            continue;
        }
        // the game left the mode the save was made in while it was written (an editor opened):
        // that save may not load (see save_game); save again once the game allows it
        if (game::mode_id() != p.mode) {
            H->log(M, SK_WARN, "world: the game went from %s to %s during the save for player %u: saving again",
                   modes::mode_name(p.mode), modes::mode_name(game::mode_id()), p.peer);
            p.need_save = true;
            p.next_try = now + 2000;
            p.latest = 0;
            i++;
            continue;
        }
        if (g_planet_save_fix && p.mode == modes::kSpace && g_saved_at && g_planet_write_at >= g_saved_at) {
            H->log(M, SK_WARN, "world: the save for player %u was written on a planet (%llu ms after it was posted, the ship had landed): "
                   "saving again off the planet", p.peer, (unsigned long long)(g_planet_write_at - g_saved_at));
            g_planet_saves++; // (g_planet_write_at stays: a share that went out with the same save sees it too)
            p.need_save = true;
            p.next_try = now + 1000;
            p.latest = 0;
            i++;
            continue;
        }
        if (p.latest && g_box_seen_at < g_saved_at && g_share_settle_fix && p.saves < 3) {
            // BUG-0276: no box: was anything written at all? A save the game dropped leaves the
            // slot's older files, possibly of another stage
            std::string planet;
            bool missing = false;
            std::wstring slot = current_slot(planet, missing);
            uint64_t posted = ((uint64_t)g_saved_ft.dwHighDateTime << 32) | g_saved_ft.dwLowDateTime;
            uint64_t wrote = slot.empty() ? 0 : newest_write(slot);
            bool stale = wrote && posted && wrote + 20000000ull < posted; // 2 s of slack for coarse file times
            if (g_settle_reset_fix && wrote && g_saved_base && wrote <= g_saved_base)
                stale = true; // nothing newer than before the save (the slack let those files pass)
            if (stale) {
                H->log(M, SK_WARN, "world: no saved box and no file written %llu ms after the save for player %u: saving again (try %d)",
                       (unsigned long long)(now - g_saved_at), p.peer, p.saves + 2);
                g_stale_saves++;
                p.saves++;
                p.need_save = true;
                p.next_try = now + 1000;
                p.latest = 0;
                i++;
                continue;
            }
        }
        if (p.latest && g_box_seen_at < g_saved_at)
            H->log(M, SK_INFO, "world: no saved box %llu ms after the save: sharing anyway",
                   (unsigned long long)(now - g_saved_at));
        else if (p.latest && g_saved_at) // support log: the save's length (its box came up)
            H->log(M, SK_INFO, "world: the save for player %u was written in %llu ms (try %d)", p.peer,
                   (unsigned long long)(g_box_seen_at - g_saved_at), p.saves + 1);
        std::string err;
        if (!share_now(p.peer, err) && g_planet_missing && ++p.saves < 3) {
            // the save did not write the played planet's file (yet): save again rather than send
            // another planet of the slot
            H->log(M, SK_WARN, "world: %s: saving again (try %d)", err.c_str(), p.saves + 1);
            p.need_save = true;
            p.next_try = now + 2000;
            p.latest = 0;
            i++;
            continue;
        }
        if (!err.empty())
            g_feed("cannot share the world: " + err);
        uint8_t fpeer = p.peer;
        uint32_t ftag = p.tag;
        bool failed = !err.empty(), missing = g_planet_missing;
        g_pending.erase(g_pending.begin() + i); // p is invalid from here
        if (failed && g_share_failed)
            g_share_failed(fpeer, ftag, missing); // BUG-0231: coop.cpp retries
        if (g_reload_due && !failed && g_pending.empty()) { // BUG-0332: the save has gone out to every guest
            g_reload_due = false;
            std::string planet, lerr;
            bool miss = false;
            std::wstring slot = game::mode_id() == modes::kTribe ? current_slot(planet, miss) : std::wstring();
            if (!slot.empty() && !planet.empty() && !miss && load_slot(slot, planet, lerr, std::string())) {
                g_host_reloads++;
                g_reload_at = H->time_seconds();
                g_reload_left = false;
                H->log(M, SK_INFO, "world: the host loads its own share save of the new Tribe stage (%s), as the guests do: "
                       "one ground for everybody (BUG-0332)", planet.c_str());
            } else {
                H->log(M, SK_WARN, "world: the host could not load its own Tribe share save (%s)", lerr.c_str());
            }
        }
    }
    for (auto& o : g_out) {
        if (o.done)
            continue;
        if (!o.header_sent) {
            net::WorldOffer off;
            off.world_id = o.world_id;
            off.file_count = (uint16_t)o.files.size();
            for (auto& f : o.files)
                off.total_size += (uint32_t)f.data.size();
            off.planet = o.planet;
            net::Writer w;
            off.write(w);
            if (!s.send_reliable_to(o.peer, net::MSG_WORLD_OFFER, w)) {
                o.done = true; // peer gone
                continue;
            }
            o.header_sent = true;
            s.link_of(o.peer, o.l0);
        }
        // flow control: keep a bounded number of reliable messages in flight
        // a LAN / local peer (short round trip) gets a much bigger window
        int rtt = s.rtt_of(o.peer);
        size_t window = s.paced_world_transfer ? net::kPacedWorldWindow : (rtt >= 0 && rtt < 40 ? 600 : 160);
        // BUG-9236 (4P A step 4, 2026-11-15): the chunks share the reliable queue with the game's own reliable messages
        // (spawns, damage, effects), which wait behind every queued chunk: 160 chunks on a 125 KB/s link held them over a
        // second. On: the window is what the link delivers in the round trip + 0.2 s (BUG-9098's measured rate, packets per
        // ms), 24..160. Off: 160 (60-dev).
        if (g_world_window_fix && !s.paced_world_transfer && rtt >= 40)
            if (net::Connection* c = s.conn_to(o.peer)) {
                const double w = c->pace_rate_ * (rtt + 200.0);
                window = (size_t)std::max(24.0, std::min(160.0, w));
            }
        int budget = 300;
        while (budget-- > 0 && s.pending_to(o.peer) < window && !o.done) {
            if (o.fi >= o.files.size()) {
                net::Writer w;
                w.u32(o.world_id);
                if (o.receipt) w.raw(&o.receipt, sizeof o.receipt);
                s.send_reliable_to(o.peer, net::MSG_WORLD_DONE, w);
                o.done = true;
                uint64_t ms = GetTickCount64() - o.t0;
                size_t bytes = 0;
                for (auto& f : o.files)
                    bytes += f.data.size();
                H->log(M, SK_INFO, "world: transfer to %u queued completely (%u KB in %.1f s, %.0f KB/s, rtt %d ms)", o.peer,
                       (unsigned)(bytes >> 10), ms / 1000.0, ms ? (bytes / 1024.0) / (ms / 1000.0) : 0.0, s.rtt_of(o.peer));
                g_drain.push_back({o.peer, o.t0, bytes >> 10, o.l0});
                break;
            }
            File& f = o.files[o.fi];
            if (o.off == 0) {
                net::WorldFile wf;
                wf.index = (uint16_t)o.fi;
                wf.size = (uint32_t)f.data.size();
                wf.path = f.rel;
                net::Writer w;
                wf.write(w);
                s.send_reliable_to(o.peer, net::MSG_WORLD_FILE, w);
            }
            net::WorldChunk ch;
            ch.index = (uint16_t)o.fi;
            ch.offset = (uint32_t)o.off;
            // Smaller datagrams also reduce loss on the constrained Hamachi path.
            size_t n = std::min<size_t>(s.paced_world_transfer ? net::kPacedWorldChunkBytes : 1000, f.data.size() - o.off);
            ch.data.assign(f.data.begin() + o.off, f.data.begin() + o.off + n);
            net::Writer w;
            ch.write(w);
            s.send_reliable_to(o.peer, net::MSG_WORLD_CHUNK, w);
            o.off += n;
            if (o.off >= f.data.size()) {
                o.fi++;
                o.off = 0;
            }
        }
    }
    while (!g_out.empty() && g_out.front().done)
        g_out.pop_front();
    for (size_t i = 0; i < g_drain.size();) {
        Drain& d = g_drain[i];
        net::Session::Link l;
        uint64_t ms = GetTickCount64() - d.t0;
        if (!s.link_of(d.peer, l) || ms > 600000) {
            g_drain.erase(g_drain.begin() + i); // peer gone
            continue;
        }
        if (l.pending > 0) {
            i++;
            continue;
        }
        uint32_t sent = l.sent - d.l0.sent, re = l.resends - d.l0.resends;
        H->log(M, SK_INFO, "world: transfer to %u acknowledged (%u KB in %.1f s, %.0f KB/s; packets %u, resends %u = %.0f %%, rtt %d ms)",
               d.peer, (unsigned)d.kb, ms / 1000.0, ms ? d.kb / (ms / 1000.0) : 0.0, sent, re,
               sent ? 100.0 * re / sent : 0.0, l.rtt_ms);
        g_drain.erase(g_drain.begin() + i);
    }
}

// the planet file to load from a received slot: the one the host plays (a slot holds every planet
// of the host's galaxy, old games too); an older host that names none: the first planet in it
static std::string planet_file(const std::vector<std::string>& rels, const std::string& named)
{
    for (auto& r : rels)
        if (named.empty() ? is_planet_file(r) : r == named + ".spo")
            return r;
    return {};
}

static bool dir_has(const std::wstring& dir, const std::wstring& file)
{
    return GetFileAttributesW((dir + L"\\" + file).c_str()) != INVALID_FILE_ATTRIBUTES;
}

// Spore shows a save as a disc at its star in the galaxy menu, so two slots of the
// same planet overlap. Reuse, in order: the slot that already holds this host world,
// a slot of the same planet (backed up first), else the first free GameN (slotfs::pick).
// folder the save database points to now (the slot being played), lower case, no trailing '\'
static std::wstring current_db_dir(bool lower)
{
    uintptr_t getdb = H->sym("Resource::GetDatabaseByID");
    void* db = getdb ? skg::cdecl_call<void*>(getdb, 0x4729A47u) : nullptr;
    const char16_t* loc = db ? skg::vcall<const char16_t*>(db, 0x28 / 4) : nullptr;
    std::wstring w;
    for (const char16_t* c = loc; c && *c && w.size() < 520; c++)
        w += (wchar_t)(*c == u'/' ? u'\\' : *c);
    while (!w.empty() && w.back() == L'\\')
        w.pop_back();
    if (lower)
        for (auto& ch : w)
            ch = towlower(ch);
    return w;
}

std::string game_key_for_planet(const std::string& planet)
{
    if (!is_planet_file(planet))
        return "";
    std::wstring db = current_db_dir(true);
    if (db.empty())
        return "";
    std::wstring f = widen(planet);
    for (auto& ch : f)
        ch = towlower(ch);
    return narrow(db + L"\\" + f);
}

std::string current_game_key() { return game_key_for_planet(modes::current_world_name()); }

static void (*g_slot_replaced)(const std::string&);
void set_slot_replaced_hook(void (*fn)(const std::string& dir)) { g_slot_replaced = fn; }

// Which slot a received world goes into and how it is written: slotfs.cpp (never the slot being
// played, BUG-0035; a co-op slot only for the same host world, BUG-0087; all files written or none,
// BUG-0105).

// Point the save-folder database (resource DB 0x4729A47) to `slot` and load `planet_file`
// the way the galaxy menu's Play button does (see docs/05-re-notes.md).
void set_auto_load(bool on) { g_auto_load = on; }
void set_playing_probe(bool (*probe)()) { g_playing = probe; }
void set_place_probe(uint32_t (*probe)()) { g_place = probe; }
void set_host_stage_probe(uint32_t (*probe)()) { g_host_stage = probe; }

static bool in_stage(uint32_t m)
{
    return m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv ||
           m == modes::kSpace;
}

// A save is loaded from the galaxy menu, the way the game itself does it, never straight from a
// running stage (docs/re/space.md "Loading a save while a stage runs"): from Space that crashed
// (also the game's own ReloadCurrentGame: kLoadGameMode is entered with the active star already
// cleared and the space mode's exit 0xFDCED0 -> 0xFDA9E0 leaves the solar system of a null cStar),
// from Cell the cell pool was freed under our adapter, and a space save loaded from Cell kept the
// old CurrentGameName ("Karke.spo"), so the next save wrote the wrong planet. The game's quit
// message 0x4715068 (handled by 0xB63610) saves the game and leaves any stage for the galaxy menu
// (in space: the planet first); the save is loaded once the menu is up (~1 s + kMenuSettle). A
// request that comes while the game is in the menu waits for the settle too and also loads outside
// the frame: a world received in the menu right after it opened was loaded at once from inside
// Present and the menu's planet faulted (docs/re/space.md 8.3).
bool load_slot(const std::wstring& slot, const std::string& planet_file, std::string& err, const std::string& share_host)
{
    if (!H->sym("Resource::GetDatabaseByID") || !H->sym("Simulator::cGamePersistenceManager::LoadGameByName")) {
        err = "load symbols missing";
        return false;
    }
    // queued: via_menu_tick (every frame) leaves a running stage for the galaxy menu, waits there
    // until the menu has settled and loads outside the frame; the newest request wins
    double since = g_via_menu.on ? g_via_menu.since : H->time_seconds();
    double posted = g_via_menu.on ? g_via_menu.posted : 0;
    g_via_menu = ViaMenu{true, slot, planet_file, since, posted, !share_host.empty(), share_host};
    g_intro_offer_checked = false;
    via_menu_tick();
    return true;
}

static bool load_now(const std::wstring& slot, const std::string& planet_file, std::string& err)
{
    uintptr_t getdb = H->sym("Resource::GetDatabaseByID");
    uintptr_t getmgr = H->sym("Simulator::cGamePersistenceManager::Get");
    uintptr_t loadby = H->sym("Simulator::cGamePersistenceManager::LoadGameByName");
    if (!getdb || !getmgr || !loadby) {
        err = "load symbols missing";
        return false;
    }
    void* db = skg::cdecl_call<void*>(getdb, 0x4729A47u);
    void* mgr = skg::cdecl_call<void*>(getmgr);
    if (!db || !mgr) {
        err = "save database not available";
        return false;
    }
    std::u16string dir;
    for (wchar_t c : slot)
        dir += (char16_t)(c == L'\\' ? L'/' : c);
    if (dir.empty() || dir.back() != u'/')
        dir += u'/';
    std::u16string name; // UTF-8 -> UTF-16 (a planet named "Земля" did not load)
    for (wchar_t c : widen(planet_file))
        name += (char16_t)c;
    // Refuse a damaged or incompatible creator attachment before switching the save DB.
    if (!creations::restore_guest_model(narrow(slot + L"\\" + widen(planet_file)), err)) return false;
    skg::vcall<bool>(db, 0x1C / 4); // Close
    if (!skg::vcall<bool>(db, 0x2C / 4, dir.c_str())) { // SetLocation
        err = "SetLocation failed";
        return false;
    }
    if (!skg::vcall<bool>(db, 0x18 / 4, 3, 6, 0)) { // Open(ReadWrite, CD::Default, autoOpen=false)
        err = "Open failed";
        return false;
    }
    // BUG-0284: in the galaxy menu the player's record is empty (the game's menu reset clears it);
    // one left over from the old world must not meet the new slot's stars
    if (g_menu_player_fix && game::mode_id() == modes::kMenu) {
        uintptr_t empid = H->sym("Simulator::GetPlayerEmpireID"), reset = H->sym("SporeCoop::SpacePlayerData_Reset");
        uint32_t id = empid ? skg::cdecl_call<uint32_t>(empid) : 0xFFFFFFFFu;
        if (id != 0xFFFFFFFFu && reset) {
            H->log(M, SK_WARN, "world: the galaxy menu still holds the old world's player empire %08X: cleared it", id);
            skg::cdecl_call<void>(reset);
            g_menu_player_cleared++;
        }
    }
    // the star manager keeps the stars of the previously selected slot: reload them
    uintptr_t starget = H->sym("Simulator::cStarManager::Get"), readstars = H->sym("Simulator::cStarManager::ReadStarsFromSaveDB");
    if (starget && readstars)
        if (void* sm = skg::cdecl_call<void*>(starget))
            skg::thiscall<void>(readstars, sm);
    // the menu intro must not survive into the stage (see end_menu_intro); in the menu nothing else plays
    end_menu_intro(game::mode_id() == modes::kMenu, "at the load");
    skg::thiscall<void>(loadby, mgr, name.c_str());
    g_shared_loads++; // BUG-9223: a copy of the host's world is loaded here
    H->log(M, SK_INFO, "world: loading %s from %s", planet_file.c_str(), narrow(slot).c_str());
    return true;
}

static bool finish(const std::string& host_name, uint64_t receipt)
{
    uint32_t crc = 0;
    for (auto& [i, f] : g_in.files) {
        crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
        crc = net::crc32_update(crc, f.data.data(), f.data.size());
    }
    if (crc != g_in.offer.world_id || g_in.files.size() != g_in.offer.file_count ||
        g_in.received != g_in.offer.total_size) {
        g_feed("world transfer failed: checksum mismatch");
        g_in = In{};
        return false;
    }
    const bool launch = g_guest_launch.join && g_guest_launch.planet == g_in.offer.planet + ".spo" &&
                        g_guest_launch.checksum == crc;
    if (g_guest_launch.join && !launch && g_guest_launch.received_slot.empty()) {
        g_in = In{};
        return true; // a different transfer was already in flight before the launch request
    }
    // BUG-0847: every file of the offer, in full (the checksum covers only what arrived)
    uint64_t got = 0;
    for (auto& [i, f] : g_in.files)
        got += f.data.size();
    if (slotfs::g_collect_fix && (g_in.files.size() != g_in.offer.file_count || got != g_in.offer.total_size)) {
        H->log(M, SK_WARN, "world: the world from %s is incomplete: %u of %u files, %llu of %u bytes", host_name.c_str(),
               (unsigned)g_in.files.size(), (unsigned)g_in.offer.file_count, (unsigned long long)got, g_in.offer.total_size);
        g_feed("world transfer failed: the world is incomplete");
        g_in = In{};
        return false;
    }
    std::vector<std::string> rels;
    for (auto& [i, f] : g_in.files) {
        if (!safe_rel(f.rel)) { // checked on arrival already; never write outside the slot
            g_in = In{};
            return false;
        }
        rels.push_back(f.rel);
    }
    std::string planet = planet_file(rels, g_in.offer.planet);
    std::string note;
    std::wstring slot = slotfs::pick(games_dir(), current_db_dir(), host_name, g_in.offer.planet, planet, !g_auto_load, note);
    if (slot.empty()) {
        g_feed("world transfer failed: no free save slot");
        g_in = In{};
        return false;
    }
    if (!note.empty())
        g_feed(note);
    std::vector<const File*> files;
    for (auto& [i, f] : g_in.files)
        files.push_back(&f);
    std::string werr;
    bool moved = false;
    bool wrote = slotfs::write_or_fallback(games_dir(), slot, current_db_dir(), files, host_name, g_in.offer.planet,
                                           planet, crc, werr, moved);
    if (moved) {
        H->log(M, SK_WARN, "world: the old copy was in use: the world went into %s", narrow(slot).c_str());
        g_feed("the old copy of " + host_name + "'s world was in use: the world went into another save slot");
    }
    if (!wrote) {
        // not marked, not loaded: a half-written world hung or faulted in LoadGame
        H->log(M, SK_WARN, "world: could not write the world into %s: %s", narrow(slot).c_str(), werr.c_str());
        g_feed("could not save the world of " + host_name + ": " + werr);
        g_in = In{};
        return false;
    }
    if (launch) g_guest_launch.received_slot = slot;
    if (g_slot_replaced) { // BUG-0225: refunds owed to the game that was in this slot are void
        std::wstring low = slot;
        while (!low.empty() && low.back() == L'\\')
            low.pop_back();
        for (auto& ch : low)
            ch = towlower(ch == L'/' ? L'\\' : ch);
        g_slot_replaced(narrow(low));
    }
    std::string slot_name = narrow(slot.substr(slot.find_last_of(L'\\') + 1));
    uint64_t in_ms = GetTickCount64() - g_in.t0;
    H->log(M, SK_INFO, "world: received %u bytes into %s in %.1f s (%.0f KB/s)", g_in.received, narrow(slot).c_str(),
           in_ms / 1000.0, in_ms ? (g_in.received / 1024.0) / (in_ms / 1000.0) : 0.0);
    std::string err;
    if (planet == "snapshot.spo") // the game's temporary file of an unsaved game: loading it crashes
        planet.clear();
    // never another planet of the slot: that is another game of the host (an old one)
    if (planet.empty())
        err = g_in.offer.planet.empty() ? "the host has not saved its game yet"
                                         : "the planet " + g_in.offer.planet + " is not in it";
    H->log(M, SK_INFO, "world: the host plays %s: loading %s", g_in.offer.planet.c_str(),
           planet.empty() ? "nothing" : planet.c_str());
    g_in = In{};
    // BUG-0452: a creature of the host's world has parts this game does not have (another parts pack or
    // a mod): loading the world faulted at 0x41F3B in the game's model bake. Not loaded; the player
    // is told why
    if (std::string need = creations::world_missing_parts(); !need.empty() && !planet.empty()) {
        H->log(M, SK_WARN, "world: not loading %s: the host's creature(s) %s use parts this game does "
               "not have (BUG-0452)", planet.c_str(), need.c_str());
        g_feed("cannot load " + host_name + "'s world: their creature " + need + " uses parts this game does "
               "not have. Install the pack or mod they come from, or the host replaces those parts");
        return false;
    }
    // a player in its own editor (everybody evolves its own creature) loads it when it is back:
    // loading a world under an open editor crashed the game
    uint32_t mode = game::mode_id();
    if (g_auto_load && !planet.empty() && (mode == modes::kEditor || mode == modes::kEdit || g_editor_hold)) {
        g_deferred = Deferred{true, slot, planet, host_name, 0};
        g_feed("the world of " + host_name + " is loaded when you leave the editor");
        return true;
    }
    if (g_auto_load && !planet.empty() && load_slot(slot, planet, err, host_name)) {
        if (receipt && !launch) {
            g_wait_resume = {receipt, slot, 0, game::stage_epoch(modes::kCell), 0, 0};
            g_wait_resume_until = GetTickCount64() + 30000;
        }
        g_feed("loading the world of " + host_name + "...");
        return true;
    }
    g_feed("world of " + host_name + " saved as " + slot_name + ": load it from the main menu" +
           (err.empty() ? "" : " (" + err + ")"));
    return err.empty();
}

void on_message(uint8_t type, net::Reader& r, const std::string& host_name)
{
    switch (type) {
    case net::MSG_WORLD_OFFER: {
        g_guest_resume = {};
        g_wait_resume = {};
        g_in = In{};
        bool got = g_in.offer.read(r);
        if (got && net::g_fix.name_clean) // BUG-0774: the planet name goes into logs and the slot marker
            g_in.offer.planet = utf8::clean_text(g_in.offer.planet, 120);
        if (got && g_in.offer.total_size <= kMaxWorldBytes && g_in.offer.file_count <= kMaxWorldFiles) {
            g_in.active = true;
            g_feed("receiving world from " + host_name + " (" + std::to_string(g_in.offer.total_size / 1024) +
                   " KB)");
        }
        break;
    }
    case net::MSG_WORLD_FILE: {
        net::WorldFile wf;
        if (g_in.active && wf.read(r)) {
            uint64_t sum = wf.size;
            for (auto& [i, f] : g_in.files)
                if (i != wf.index)
                    sum += f.data.size();
            if (!safe_rel(wf.path) || wf.index >= g_in.offer.file_count || sum > g_in.offer.total_size) {
                H->log(M, SK_WARN, "world: rejected file %u '%s' (%u bytes) from %s", wf.index,
                       utf8::clean_text(wf.path, 200).c_str(), wf.size, host_name.c_str()); // BUG-0774: a refused name may hold anything
                g_feed("the world from " + host_name + " was rejected (bad file name or size)");
                if (g_guest_launch.join) g_guest_launch.phase = LaunchMessage::Cancel;
                g_in = In{};
                break;
            }
            File& f = g_in.files[wf.index];
            f.rel = wf.path;
            f.data.resize(wf.size);
        }
        break;
    }
    case net::MSG_WORLD_CHUNK: {
        net::WorldChunk ch;
        if (g_in.active && ch.read(r)) {
            auto it = g_in.files.find(ch.index);
            if (it != g_in.files.end() && (uint64_t)ch.offset + ch.data.size() <= it->second.data.size()) {
                memcpy(it->second.data.data() + ch.offset, ch.data.data(), ch.data.size());
                g_in.received += (uint32_t)ch.data.size();
            }
        }
        break;
    }
    case net::MSG_WORLD_DONE: {
        uint64_t receipt = 0;
        if (r.left() >= 4 + sizeof receipt && r.u32() == g_in.offer.world_id)
            r.raw(&receipt, sizeof receipt);
        if (g_in.active && !finish(host_name, receipt) && g_guest_launch.join)
            g_guest_launch.phase = LaunchMessage::Cancel;
        break;
    }
    }
}

uint64_t resume_world()
{
    int food = 0;
    if (!g_resume_world || !g_guest_resume.receipt || game::mode_id() != modes::kCell ||
        !g_playing || !g_playing() || !g_guest_resume.world ||
        g_guest_resume.world != modes::current_world() || g_guest_resume.epoch != game::stage_epoch(modes::kCell) ||
        !cellsync::food_total(food) || food != g_guest_resume.food ||
        _wcsicmp(current_db_dir(false).c_str(), g_guest_resume.slot.c_str()) != 0)
        return 0;
    return g_guest_resume.receipt;
}

bool can_resume_world(uint64_t receipt)
{
    if (!g_resume_world || !receipt || game::mode_id() != modes::kCell ||
        save_pending() || save_busy() || (g_save_blocker && g_save_blocker()))
        return false;
    const auto it = std::find_if(g_sent_resume.begin(), g_sent_resume.end(),
                                 [receipt](const ResumeWorld& r) { return r.receipt == receipt; });
    int food = 0;
    return it != g_sent_resume.end() && it->world == modes::current_world() &&
           it->epoch == game::stage_epoch(modes::kCell) && it->write &&
           cellsync::food_total(food) && food == it->food &&
           _wcsicmp(current_db_dir(false).c_str(), it->slot.c_str()) == 0 &&
           it->write == newest_write(it->slot);
}

bool progress(uint32_t& got, uint32_t& total)
{
    got = g_in.received;
    total = g_in.offer.total_size;
    return g_in.active;
}

std::string status()
{
    std::string s = g_campaign_setup.status.empty() ? "" : g_campaign_setup.status + "\n";
    if (g_remote_rules.world && g_remote_rules.world == modes::current_world() && g_remote_rules.mode == game::mode_id())
        s += "Host campaign rules: " + std::to_string(g_remote_rules.rules.seats) + " player slots.\n" +
             "Host city takeover effort: " + std::to_string(g_remote_rules.rules.takeover_percent()) + "%\n";
    if (!g_intro_planet.empty() && g_via_menu.on && g_via_menu.share && g_via_menu.planet == g_intro_planet)
        s += "shared orbital save waiting for your first flight\n";
    char b[200];
    for (auto& o : g_out) {
        snprintf(b, sizeof b, "sending world to %u: file %u/%u\n", o.peer, (unsigned)o.fi, (unsigned)o.files.size());
        s += b;
    }
    for (auto& p : g_pending) { // tests (BUG-0140): a share waiting for its save, or for the save to be written
        snprintf(b, sizeof b, "share for %u %s\n", p.peer, p.need_save ? "waits for its save" : "saved, being written");
        s += b;
    }
    // tests (BUG-0112, BUG-0166, BUG-0074, BUG-0157)
    snprintf(b, sizeof b, "world saves posted %u, for shares %u, shares dropped %u, loads dropped %u, loads held %u%s%s\n",
             g_saves_posted, g_share_saves, g_shares_dropped, g_loads_dropped, g_loads_held,
             g_via_menu.on ? ", load queued" : "", g_deferred.on ? ", load after the editor" : "");
    s += b;
    snprintf(b, sizeof b, "share saves held while the stage settled %u, shares saved again (nothing written) %u\n",
             g_settle_waits, g_stale_saves); // tests (BUG-0276)
    s += b;
    snprintf(b, sizeof b, "shares saved again (written on a planet) %u\n", g_planet_saves); // tests (BUG-0357)
    s += b;
    snprintf(b, sizeof b, "saved box: questions left alone %u, Enters for an OK outside the window %u\n", g_box_questions,
             g_box_enters); // tests (BUG-0846, BUG-0806)
    s += b;
    snprintf(b, sizeof b, "silent autosaves %u, confirmed %u, pause-menu fallbacks %u%s; Tribe entry shares held for "
             "villages %u (to the 20 s %u)\n", g_silent_autosaves, g_silent_autosaves_confirmed,
             g_silent_autosave_fallbacks, g_silent_autosave_failed ? " (now: pause-menu)" : "", g_entry_holds,
             g_entry_hold_timeouts); // tests (BUG-9304)
    s += b;
    snprintf(b, sizeof b, "shares refused (a save file unreadable) %u, staged moves tried again %u\n", g_collect_failures,
             slotfs::g_move_retries); // tests (BUG-0847, BUG-0848)
    s += b;
    snprintf(b, sizeof b, "stale menu player cleared %u\n", g_menu_player_cleared); // tests (BUG-0284)
    s += b;
    if (g_in.active) {
        snprintf(b, sizeof b, "receiving world: %u/%u bytes\n", g_in.received, g_in.offer.total_size);
        s += b;
    }
    // tests: a cinematic running (the menu intro before a join, a caption) holds the input
    if (uint8_t* cm = (uint8_t*)cinematic_mgr(); cm && *(uint32_t*)(cm + kCineState)) {
        snprintf(b, sizeof b, "cinematic %08X playing%s\n", *(uint32_t*)(cm + kCineId),
                 *(uint32_t*)(cm + kCineId) == kMenuIntroId ? " (menu intro)" : "");
        s += b;
    }
    if (g_intros_ended || g_intros_at_once) {
        snprintf(b, sizeof b, "menu intro ended %u (not started %u), menu splash hidden %u\n", g_intros_ended, g_intros_at_once, g_splash_hidden);
        s += b;
    }
    if (g_pause_share_waits) // tests (upstream BUG-1577)
        s += "shares that waited for the pause menu or a dialog " + std::to_string(g_pause_share_waits) +
             " (share_not_paused=" + std::to_string((int)g_share_not_paused_fix) + ")\n";
    if (g_device_load_waits || g_test_device_busy || g_device_lost) // tests (upstream BUG-1537)
        s += "loads delayed for the graphics device " + std::to_string(g_device_load_waits) + " (active_device=" +
             std::to_string((int)g_active_device_fix) + ", device_lost=" + std::to_string((int)g_device_lost) +
             ", test_busy=" + std::to_string((int)g_test_device_busy) + ")\n";
    return s;
}

bool restart_point(std::wstring& slot, std::string& planet)
{
    slot = current_db_dir(false);
    planet = modes::current_world_name();
    if (!is_planet_file(planet)) planet.clear();
    return !slot.empty() && !planet.empty();
}

bool load_local(const std::string& slot_name, const std::string& planet, std::string& err)
{
    std::string file = planet.size() > 4 && planet.compare(planet.size() - 4, 4, ".spo") == 0 ? planet : planet + ".spo";
    std::wstring slot = games_dir() + L"\\" + widen(slot_name);
    if (GetFileAttributesW((slot + L"\\" + widen(file)).c_str()) == INVALID_FILE_ATTRIBUTES) {
        err = "no " + file + " in " + narrow(slot);
        return false;
    }
    return load_slot(slot, file, err);
}

constexpr uint32_t kGalaxyBlob = 0x31574353u; // "SCW1"

uint64_t current_save_write()
{
    const std::wstring slot = current_db_dir(false);
    return slot.empty() ? 0 : newest_write(slot);
}

bool galaxy_pack(std::vector<uint8_t>& blob, std::string& planet, std::string& err, const std::string& planet_file)
{
    std::string cur;
    bool missing = false;
    // 2026-11-18 review: packed from the main menu (a hand-over there) the game's world name is no planet, and the
    // save folder's first .spo was named: another planet of that folder could be stored as this one
    const std::wstring slot = current_slot(cur, missing, planet_file);
    if (missing) {
        err = "the planet is not saved yet";
        return false;
    }
    if (slot.empty()) {
        err = "no saved game found";
        return false;
    }
    std::vector<File> files;
    if (!slotfs::collect(slot, files, err) || !creations::archive_world_designs(files, err))
        return false;
    if (files.empty() || files.size() > kMaxWorldFiles) {
        err = files.empty() ? "the save folder is empty" : "too many files in the save";
        return false;
    }
    planet = cur.size() > 4 ? cur.substr(0, cur.size() - 4) : "";
    for (auto& f : files)
        if (planet.empty() && is_planet_file(f.rel))
            planet = f.rel.substr(0, f.rel.size() - 4);
    net::Writer w;
    w.u32(kGalaxyBlob);
    w.str8(planet);
    w.u16((uint16_t)files.size());
    for (auto& f : files) {
        w.str16(f.rel);
        w.u32((uint32_t)f.data.size());
        w.raw(f.data.data(), f.data.size());
    }
    if (w.data.size() > kMaxWorldBytes) {
        err = "the world is over the size limit";
        return false;
    }
    blob = std::move(w.data);
    H->log(M, SK_INFO, "world: packed %s for the galaxy server (%u files, %u bytes)", narrow(slot).c_str(),
           (unsigned)files.size(), (unsigned)blob.size());
    return true;
}

bool galaxy_install(const std::vector<uint8_t>& blob, const std::string& owner, std::string& err)
{
    net::Reader r(blob.data(), blob.size());
    if (r.u32() != kGalaxyBlob) {
        err = "not a world of the galaxy server";
        return false;
    }
    const std::string named = r.str8();
    const uint16_t n = r.u16();
    if (!r.ok() || n == 0 || n > kMaxWorldFiles) { // (before anything is sized from it: 2026-11-18 review)
        err = "the stored world is damaged";
        return false;
    }
    if (game::mode_id() == modes::kEditor || game::mode_id() == modes::kEdit) { // (a load under an open editor: never)
        err = "an editor is open: enter the planet again after it";
        return false;
    }
    std::vector<File> files(n);
    uint32_t crc = 0;
    std::vector<std::string> rels;
    for (auto& f : files) {
        f.rel = r.str16();
        const uint32_t size = r.u32();
        if (!r.ok() || size > r.left() || !safe_rel(f.rel)) {
            err = "the stored world is damaged";
            return false;
        }
        f.data.resize(size);
        r.raw(f.data.data(), size);
        crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
        crc = net::crc32_update(crc, f.data.data(), f.data.size());
        rels.push_back(f.rel);
    }
    if (!r.ok() || n == 0) {
        err = "the stored world is damaged";
        return false;
    }
    std::string planet = planet_file(rels, named);
    if (planet.empty() || planet == "snapshot.spo") {
        err = "the planet " + named + " is not in the stored world";
        return false;
    }
    std::string note;
    std::wstring slot = slotfs::pick(games_dir(), current_db_dir(), owner, named, planet, !g_auto_load, note);
    if (slot.empty()) {
        err = "no free save slot";
        return false;
    }
    std::vector<const File*> fs;
    for (auto& f : files)
        fs.push_back(&f);
    bool moved = false;
    if (!slotfs::write_or_fallback(games_dir(), slot, current_db_dir(), fs, owner, named, planet, crc, err, moved))
        return false;
    H->log(M, SK_INFO, "world: the galaxy's world of %s went into %s: loading %s", named.c_str(), narrow(slot).c_str(),
           planet.c_str());
    return load_slot(slot, planet, err);
}

static int c_worldfix(void*, int argc, const char* const* argv, SkOut* out)
{
    struct Sw {
        const char* name;
        bool* on;
    } sw[] = {{"busy_slot", &slotfs::g_busy_fix},       {"slot_match", &slotfs::g_match_fix},
              {"write_check", &slotfs::g_write_fix},    {"world_reset", &g_world_reset_fix},
              {"share_drop_peer", &g_drop_peer_fix},    {"share_one_save", &g_one_save_fix},
              {"load_in_editor", &g_editor_load_fix}};
    if (argc > 2 && !strcmp(argv[1], "queue")) { // tests: several guests wait for the world at once
        for (int i = 2; i < argc; i++) {
            std::string err;
            share_with((uint8_t)atoi(argv[i]), err, true);
        }
        H->out_printf(out, "queued %d share(s)\n", argc - 2);
        return 0;
    }
    if (argc > 1 && !strcmp(argv[1], "failnext")) { // tests (BUG-0231): the next share_now fails once
        g_fail_next = true;
        H->out_printf(out, "the next share fails once\n");
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "retry")) { // tests (BUG-0301): retry of a refused share save, ms
        g_share_retry_ms = (unsigned)atoi(argv[2]);
        H->out_printf(out, "share save retry %u ms\n", g_share_retry_ms);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "landsave")) { // tests (BUG-0357): the ship lands <ms> after the next Space share save (-1 off)
        g_land_after_ms = atoi(argv[2]);
        g_land_at = 0;
        H->out_printf(out, "land %d ms after the next share save\n", g_land_after_ms);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "devbusy")) { // tests (upstream BUG-1537): as a minimized window / lost device
        g_test_device_busy = atoi(argv[2]) != 0;
        H->out_printf(out, "device busy test %d\n", g_test_device_busy ? 1 : 0);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "autoload")) { // tests: auto_load_world of coop.ini
        g_auto_load = atoi(argv[2]) != 0;
        H->out_printf(out, "auto_load_world %d\n", g_auto_load ? 1 : 0);
        return 0;
    }
    for (auto& x : sw)
        if (argc > 2 && !strcmp(argv[1], x.name))
            *x.on = atoi(argv[2]) != 0;
    if (argc > 2 && !strcmp(argv[1], "all"))
        for (auto& x : sw)
            *x.on = atoi(argv[2]) != 0;
    for (auto& x : sw)
        H->out_printf(out, "%s %d\n", x.name, *x.on ? 1 : 0);
    return 0;
}

// BUG-9210
void set_share_hold(std::function<bool(uint8_t, uint64_t)> hold) { g_share_hold = std::move(hold); }
void set_entry_share_hold(bool (*hold)(uint64_t)) { g_entry_hold = hold; }
bool entry_share_held()
{
    for (const auto& p : g_pending)
        if (!p.need_save || !p.entry_held)
            return false;
    return !g_pending.empty();
}
uint32_t shared_loads() { return g_shared_loads; }

} // namespace world
