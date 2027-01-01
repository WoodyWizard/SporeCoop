#if !defined(WORLD_PENDING_TEST_ONLY) && !defined(WORLD_DRAIN_TEST_ONLY)
// World sharing: the host streams its current save folder (AppData\Spore\Games\GameN)
// to a joining guest, who stores it as a new save slot. See docs/03-gameplay.md 3.2.
#include "share_wait.h"
#include "world.h"
#include "lifecycle.h"
#include "player_life.h"

#include <winsock2.h>
#define WIN32_LEAN_AND_MEAN
#include <shlobj.h>
#include <windows.h>

#include <cstdio>
#include <algorithm>
#include <atomic>
#include <deque>
#include <map>
#include <memory>
#include <new>

#include "cellsync.h"
#include "creature_rivals.h"
#include "creature_rivals_logic.h"
#include "game.h"
#include "history.h"
#include "host_busy.h"
#include "pause_guard_rt.h"
#include "i18n.h"
#include "own_progress.h"
#include "own_world.h"
#include "rivals.h"
#include "settings.h"
#include "sporekit_game.hpp"
#include "world_id.h"
#include "modes.h"
#include "mouse.h"
#include "coop_ui.h"
#include "share_logic.h"
#include "slotfs.h"
#include "space_ext.h"
#include "space_rivals.h"
#include "tribe_rivals.h"
#include "world_path.h"
#include "world_resume.h"
#include "world_rx.h"
#include "net/fixes.h"
#include "net/utf8.h"
#include "net/session.h"
#include "sui.h"
#include "fixes.h"
#include "creations.h"
#include "modsdk_hooks.h"
#include "savestrip.h"
#include "spacecoop.h"
#include "store.h"

namespace creature_rivals {
bool peer_recently_active(uint8_t peer, double max_age_s);
}
namespace coop_core {
bool peer_needs_world_recovery(uint8_t peer, uint32_t cur_mode, uint32_t cur_world);
void host_busy_long_wait(const char* what);
}

namespace world {

static const SkHost* H;
static SkMod* M;
static std::function<void(const std::string&)> g_feed;

using File = slotfs::File;

struct Out {
    uint8_t peer;
    std::vector<File> files;
    uint32_t world_id = 0;
    uint64_t resume_receipt = 0; // BUG-0869: non-zero for Cell world shares (appended to MSG_WORLD_DONE)
    std::string planet;
    size_t fi = 0, off = 0;
    bool header_sent = false;
    bool done = false;
    uint64_t t0 = GetTickCount64(); // support log: how long the transfer took
    net::Session::Link l0;          // the link's counters at the offer (BUG-0405: resends of the transfer)
    // BUG-1877: adaptive WAN window pacing (track acked chunk rate over 500 ms intervals)
    size_t msgs_queued = 0;
    uint64_t rate_t = 0;
    size_t rate_acked = 0;
    double chunks_per_sec = 0.0;
    bool rate_sampled = false;

    net::Writer done_message() const
    {
        net::Writer w;
        world_resume::WorldDone{world_id, resume_receipt != 0, resume_receipt}.write(w);
        return w;
    }
};

// BUG-1744: release Out::files immediately whenever a transfer completes, cancels, or is replaced
static void release_out(Out& o)
{
    o.done = true;
    std::vector<File>().swap(o.files);
}

#endif // !WORLD_PENDING_TEST_ONLY && !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_PENDING_TEST_ONLY)
// BUG-0405 / BUG-2161: a queued transfer is watched until the specific connection has acknowledged
// the entire reliable prefix through MSG_WORLD_DONE (including earlier gaps and fragments), ignoring
// any unrelated reliable messages queued afterwards and discarding the boundary on disconnect/reconnect.
struct Drain {
    uint8_t peer;
    uint32_t conn_id;
    uint64_t rel_end;
    uint64_t t0;
    size_t kb;
    net::Session::Link l0;
};
static std::vector<Drain> g_drain;

static bool drain_in_flight(uint8_t peer)
{
    for (const auto& d : g_drain)
        if (d.peer == peer)
            return true;
    return false;
}

static void drop_drain(uint8_t peer)
{
    g_drain.erase(std::remove_if(g_drain.begin(), g_drain.end(),
                                 [peer](const Drain& d) { return d.peer == peer; }),
                  g_drain.end());
}

static void begin_drain(net::Session& s, uint8_t peer, uint64_t t0, size_t kb, const net::Session::Link& l0)
{
    drop_drain(peer);
    uint32_t conn_id = 0;
    uint64_t rel_end = 0;
    if (!s.rel_prefix_end(peer, conn_id, rel_end))
        return;
    g_drain.push_back({peer, conn_id, rel_end, t0, kb, l0});
}

static void drain_tick(net::Session& s)
{
    for (size_t i = 0; i < g_drain.size();) {
        Drain& d = g_drain[i];
        net::Session::Link l;
        bool acked = false;
        uint64_t ms = GetTickCount64() - d.t0;
        if (!s.rel_prefix_status(d.peer, d.conn_id, d.rel_end, acked) || !s.link_of(d.peer, l) || ms > 600000) {
            g_drain.erase(g_drain.begin() + i); // peer gone, replaced by a new connection, or timed out
            continue;
        }
        if (!acked) {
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
#endif // !WORLD_PENDING_TEST_ONLY
#if !defined(WORLD_PENDING_TEST_ONLY) && !defined(WORLD_DRAIN_TEST_ONLY)

using In = world_rx::Transfer;

// BUG-0785: the names Windows opens as devices (con, nul, com1, lpt1.spo ...) are refused too: CreateFileW opened
// the device instead of a file of the slot, the write went nowhere (or waited on a serial port) and the world counted
// as written without that file. `coop.fix world.device_names off`: the check before (world_path.h).
static bool g_device_names_fix = true;
COOP_FIX("world.device_names", "BUG-0785", g_device_names_fix, "world: a received file named as a Windows device (con, nul, com1, lpt1.spo) is refused");
static bool safe_rel(const std::string& rel) { return world_path::safe_rel(rel, g_device_names_fix); }

static std::deque<Out> g_out;
static std::function<void(uint8_t, const std::vector<const std::vector<uint8_t>*>&)> g_share_hook;
void set_share_hook(std::function<void(uint8_t, const std::vector<const std::vector<uint8_t>*>&)> f) { g_share_hook = std::move(f); }
static std::function<bool(uint8_t)> g_species_busy;
void set_species_busy_probe(std::function<bool(uint8_t)> f) { g_species_busy = std::move(f); }
static bool g_auto_load = true;
static In g_in;

// BUG-0869 (0.8.0 WP-C): Cell warm reconnect reuses the guest's unchanged Cell world instead of a new MSG_WORLD_OFFER transfer.
static_assert(world_resume::kCellMode == modes::kCell && world_resume::kEditMode == modes::kEdit &&
                  world_resume::kLoadMode == modes::kLoad && world_resume::kEditorMode == modes::kEditor &&
                  world_resume::kMenuMode == modes::kMenu,
              "world_resume.h mode ids");
static bool g_warm_reconnect_fix = true;
COOP_FIX("cell.warm_reconnect", "BUG-0869", g_warm_reconnect_fix,
         "cell: a reconnecting guest reuses its already loaded, unchanged Cell world instead of downloading the save again");
static world_resume::HostLedger g_host_ledger;
static std::atomic<uint64_t> g_receipt_serial{0};
static uint64_t g_save_gen = 0; // monotonic host save counter; bumped on every save
static unsigned g_warm_resumes = 0;
static unsigned g_warm_fallbacks = 0;
static unsigned g_world_offers_sent = 0;
static unsigned g_world_offers_recv = 0;
static world_resume::GuestState g_guest_resume;
static std::string g_join_raw_addr;
static std::string g_join_resolved_addr;
static double g_guest_key_check_at = -100.0;

WORLD_STATE("world.warm_resume_host", &g_warm_reconnect_fix, [] { g_host_ledger.clear(); },
            []() -> size_t { return g_host_ledger.size(); });

// WP-081-5 (BUG-1566): in Creature/Cell Rivals, each rival player has their own species, nest,
// and evolution bar, and creations.cpp already syncs the host's evolved species live to guests.
// Skipping unnecessary post-editor full MSG_WORLD shares lets rival guests keep playing
// uninterrupted. Never skips manual shares (tag == 0), first-join shares, stage transitions,
// planet changes, or menu/other-stage recovery shares.
static bool g_editor_no_reload_fix = true;
COOP_FIX("rivals.editor_no_reload", "BUG-1566", g_editor_no_reload_fix,
         "rivals: skip unnecessary full world reload shares to rival guests when host returns from a same-stage editor");
static unsigned g_editor_share_skipped = 0;

// BUG-1578 (GitHub #223): returning from a Space design/creation editor never requires reloading guests' entire galaxy
// saves (creations sync live, and in Space Rivals empires/designs are isolated). Skipping the post-editor world share
// stops host editor visits from forcing guest galaxy reloads and resetting rival homeworlds/colonies.
static bool g_space_editor_no_reload_fix = true;
COOP_FIX("space.editor_no_reload", "BUG-1578", g_space_editor_no_reload_fix,
         "space: skip unnecessary full-galaxy world reload shares to guests when host returns from a Space editor");
static unsigned g_space_editor_skipped = 0;

bool space_editor_no_reload_fix() { return g_space_editor_no_reload_fix; }
void note_space_editor_skip(uint8_t peer, uint32_t mode)
{
    g_space_editor_skipped++;
    if (H && M)
        H->log(M, SK_INFO,
               "world: skipped post-editor Space world share for player %u (%s, space.editor_no_reload, BUG-1578)",
               peer, modes::mode_name(mode));
}

#endif // !WORLD_PENDING_TEST_ONLY && !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_DRAIN_TEST_ONLY)
struct PeerShareRec {
    uint32_t tag = 0;
    uint32_t mode = 0;
    uint32_t world = 0;
};
static std::map<uint8_t, PeerShareRec> g_peer_last_share;
#endif // !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_PENDING_TEST_ONLY) && !defined(WORLD_DRAIN_TEST_ONLY)
static uint32_t g_rivals_ed_prev_mode = 0;
static uint32_t g_rivals_ed_from_mode = 0;
static uint32_t g_rivals_ed_from_world = 0;
static bool g_rivals_ed_in_editor = false;
static bool g_rivals_ed_return_on = false;
static double g_rivals_ed_return_until = 0.0;
static uint32_t g_rivals_ed_return_mode = 0;
static uint32_t g_rivals_ed_return_world = 0;

static void reset_rivals_editor_tracker()
{
    g_peer_last_share.clear();
    g_rivals_ed_in_editor = false;
    g_rivals_ed_return_on = false;
    g_rivals_ed_return_until = 0.0;
    g_rivals_ed_from_mode = 0;
    g_rivals_ed_from_world = 0;
    g_rivals_ed_return_mode = 0;
    g_rivals_ed_return_world = 0;
}

static bool is_stage_mode(uint32_t m)
{
    return m == modes::kCell || m == modes::kCreature || m == modes::kTribe || m == modes::kCiv || m == modes::kSpace;
}

static void update_rivals_editor_tracker()
{
    uint32_t m = game::mode_id();
    bool is_ed = (m == modes::kEditor || m == modes::kEdit);
    double now = H ? H->time_seconds() : 0.0;
    if (m != g_rivals_ed_prev_mode) {
        if (is_ed && (g_rivals_ed_prev_mode == modes::kCreature || g_rivals_ed_prev_mode == modes::kCell ||
                      g_rivals_ed_prev_mode == modes::kTribe || g_rivals_ed_prev_mode == modes::kCiv)) {
            g_rivals_ed_in_editor = true;
            g_rivals_ed_from_mode = g_rivals_ed_prev_mode;
            g_rivals_ed_from_world = modes::current_world();
            g_rivals_ed_return_on = false;
        } else if (m == modes::kMenu) {
            g_rivals_ed_in_editor = false;
            g_rivals_ed_return_on = false;
        } else if (is_stage_mode(m)) {
            if (g_rivals_ed_in_editor) {
                g_rivals_ed_in_editor = false;
                uint32_t w = modes::current_world();
                if (m == g_rivals_ed_from_mode && w != 0 && w == g_rivals_ed_from_world) {
                    g_rivals_ed_return_on = true;
                    g_rivals_ed_return_mode = m;
                    g_rivals_ed_return_world = w;
                    g_rivals_ed_return_until = now + 90.0;
                } else {
                    g_rivals_ed_return_on = false;
                }
            } else if (g_rivals_ed_return_on && m != g_rivals_ed_return_mode) {
                g_rivals_ed_return_on = false;
            }
        }
        g_rivals_ed_prev_mode = m;
    }
    if (g_rivals_ed_return_on) {
        uint32_t w = modes::current_world();
        if (w == 0 || w != g_rivals_ed_return_world)
            g_rivals_ed_return_on = false;
        else if (cinematic_playing())
            g_rivals_ed_return_until = std::max(g_rivals_ed_return_until, now + 90.0);
        else if (now > g_rivals_ed_return_until)
            g_rivals_ed_return_on = false;
    }
}

static SaveReqTracker g_save_req_tracker;
static uint64_t g_host_save_writes = 0; // monotonic count of confirmed campaign SaveGame writes (BUG-2259)
void on_host_save()
{
    g_save_gen++;
    g_host_save_writes++;
    g_save_req_tracker.on_host_save();
}
uint64_t confirmed_autosave_req() { return g_save_req_tracker.confirmed_req; }
void on_host_start() { g_guest_resume.clear(); }

static uint64_t next_resume_receipt()
{
    LARGE_INTEGER qpc{};
    QueryPerformanceCounter(&qpc);
    uint64_t serial = g_receipt_serial.fetch_add(1, std::memory_order_relaxed) + 1;
    uint64_t pid = (uint64_t)GetCurrentProcessId();
    return world_resume::make_receipt((uint64_t)qpc.QuadPart, serial, pid, GetTickCount64());
}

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

static std::string canonical_slot_key(const std::wstring& slot, const std::string& planet_file)
{
    std::wstring w = slot;
    while (!w.empty() && (w.back() == L'\\' || w.back() == L'/'))
        w.pop_back();
    if (!planet_file.empty()) {
        w += L'\\';
        w += widen(planet_file);
    }
    for (auto& ch : w)
        ch = towlower(ch == L'/' ? L'\\' : ch);
    return narrow(w);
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
static uint64_t g_planet_write_at; // tick count of the last world write of a save in Space on a planet
static unsigned g_planet_saves;    // tests: shares saved again because their save was written on a planet
// tests (coop.worldfix landsave <ms>): the ship lands <ms> after the next Space share save is posted
// (-1 off). A landing in the frame of the post makes the game drop that save (nothing written); in
// the lab the landing came 0.3 s after the post, when the game had taken the save but not written it.
static int g_land_after_ms = -1;
static uint64_t g_land_at;
static void save_write_watch()
{
    g_save_gen++; // BUG-0869: any save write invalidates older Cell warm reconnect receipts
    if (game::mode_id() != modes::kSpace)
        return;
    uintptr_t get = H->sym("Simulator::GetCurrentContext");
    if (get && skg::cdecl_call<int>(get) == 0)
        g_planet_write_at = GetTickCount64();
}

static void install_intro_hook();
static void install_save_hook();
static void on_device_event(void*, int ev, void*); // BUG-1413
// coop.menuslot <GameN> (tests, BUG-0676): the galaxy menu shows the planets of another save slot, as when the player
// picks that slot: the save database moves there and the star manager reads its stars (the menu rebuilds its planets
// on the message 0x625D27D that sends). Outside the frame (it rebuilds UI).
// coop.menuintro (tests, BUG-1254 / BUG-1260): a game that left the galaxy menu before its start-up video ended (the lab's
// quick fixture load, a guest that joins at once) never got the video's end message 0x49731AD in the menu (BUG-0626
// refuses its GGE_intro in the stage): back in the galaxy menu its main menu panel (Galactic Adventures, ...) stays
// hidden. The video's own end message, sent here as StopMovie 0xFD79C0 sends it (MessageSend(0x49731AD, null, 0)), makes
// the menu play its intro and show the panel. Since world.menu_intro_return (BUG-1260) the mod does this by itself
// (with the skip); the command stays for diagnosis.
static int c_menuintro(void*, int, const char* const*, SkOut* out)
{
    if (game::mode_id() != modes::kMenu) {
        H->out_printf(out, "not in the galaxy menu\n");
        return 1;
    }
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm) {
        H->out_printf(out, "no message manager\n");
        return 1;
    }
    skg::vcall<void>(mm, 0x14 / 4, 0x49731ADu, (void*)nullptr, 0);
    H->out_printf(out, "the start-up video's end message sent in the galaxy menu\n");
    return 0;
}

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
    std::wstring slot_dir = games_dir() + L"\\" + widen(argv[1]);
    slotfs::Marker sm = slotfs::marker(slot_dir);
    if (sm.coop)
        creations::mount_slot_cache(sm.host, sm.planet);
    else
        creations::unmount_slot_cache();
    std::u16string dir;
    for (wchar_t c : slot_dir + L"\\")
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

// coop.continue [go] (BUG-1434): the co-op world played last (what the co-op window's Continue loads); `go` loads it from
// the galaxy menu as the button does
static int c_continue(void*, int argc, const char* const* argv, SkOut* out)
{
    std::string slot, host, planet, said;
    if (argc >= 2 && strcmp(argv[1], "list") == 0) {
        auto list = list_coop_worlds();
        if (list.empty()) {
            H->out_printf(out, "continue: none\n");
            return 1;
        }
        for (size_t i = 0; i < list.size(); i++) {
            const auto& w = list[i];
            H->out_printf(out, "  [%zu] %s / %s%s%s\n", i, w.slot.c_str(), w.planet.c_str(),
                          w.host.empty() ? "" : (" (" + w.host + "'s world)").c_str(),
                          w.own ? " [own]" : "");
        }
        return 0;
    }
    if (argc < 2 || strcmp(argv[1], "go") != 0) {
        auto list = list_coop_worlds();
        bool have = last_coop_world(slot, host, planet);
        if (!have) {
            H->out_printf(out, "continue: none\n");
            return 1;
        }
        std::string extra = list.size() > 1 ? " (+" + std::to_string(list.size() - 1) + " more)" : "";
        H->out_printf(out, "%s\n", ("continue: " + planet + " in " + slot +
                                    (host.empty() ? "" : " (" + host + "'s world)") + extra).c_str());
        return 0;
    }
    bool ok = argc >= 4 ? continue_coop_pick(argv[2], argv[3], said) : continue_coop(said);
    H->out_printf(out, "%s\n", said.c_str());
    return ok ? 0 : 1;
}

static void install_load_and_cheat_hooks(); // BUG-1672 (#3, #5)

void init(const SkHost* host, SkMod* mod, std::function<void(const std::string&)> feed)
{
    H = host;
    M = mod;
    g_feed = std::move(feed);
    H->command_add(M, "coop.worldfix",
                   "coop.worldfix [<name> 0|1 | queue <id>... | failnext | retry <ms> | landsave <ms>|-1 | menusettle <s>] - world sharing fix switches (tests: 0 = the old behaviour); "
                   "queue: shares for these players in one frame, each with a save",
                   c_worldfix, nullptr, SK_CMD_MAIN_THREAD);
    savestrip::set_write_watch(save_write_watch);
    H->command_add(M, "coop.menuslot", "coop.menuslot <GameN> - tests: the galaxy menu shows that save slot's planets (BUG-0676)",
                   c_menuslot, nullptr, SK_CMD_OUTSIDE_FRAME);
    H->command_add(M, "coop.menuintro", "coop.menuintro - tests: in the galaxy menu, the start-up video's end message (the menu plays its "
                   "intro and shows its main menu panel; BUG-1254, BUG-1260)", c_menuintro, nullptr, SK_CMD_OUTSIDE_FRAME);
    H->command_add(M, "coop.continue", "coop.continue [go] - the co-op world played last, the co-op window's Continue (BUG-1434); "
                   "go: load it from the galaxy menu", c_continue, nullptr, SK_CMD_MAIN_THREAD);
    install_intro_hook(); // BUG-0626
    install_save_hook();  // BUG-1413
    install_load_and_cheat_hooks(); // BUG-1672 (#3, #5)
    H->subscribe(M, SK_EV_DEVICE_LOST, on_device_event, nullptr);  // BUG-1537
    H->subscribe(M, SK_EV_DEVICE_RESET, on_device_event, nullptr); // BUG-1537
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
static std::wstring current_slot(std::string& planet, bool& missing)
{
    planet = modes::current_world_name(); // "Name.spo", UTF-8
    missing = false;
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
    if (!g_box_seen_at)
        H->log(M, SK_INFO, "world: the game saved box is up %llu ms after the save: confirming it",
               (unsigned long long)(g_saved_at && now >= g_saved_at ? now - g_saved_at : 0));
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
        sui::Rect r = sui::screen_rect(ok);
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
            snprintf(cmd, sizeof cmd, g_box_cursor_fix ? "click %d %d left release" : "click %d %d", x, y);
            mouse::own_click(x, y); // BUG-0551: not the player's click
            if (g_box_aside_fix && coop_ui::step_aside(x, y, 0.6))
                H->log(M, SK_INFO, "world: the co-op window steps aside for the click on the game saved box");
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
    g_box_next_check = now + 200;
    g_box_task = true;
    H->run_outside_frame(box_task, nullptr);
}

static const char* (*g_save_blocker)();
static unsigned g_saves_posted; // tests: every save_game that posted the game's save
void set_save_blocker(const char* (*probe)()) { g_save_blocker = probe; }

static FILETIME g_saved_ft; // when the last save was posted (system time, as file times)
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
// the quit there. Off: allowed (0.7.12).
static bool g_adventure_fix = true;
COOP_FIX("world.adventure_saves", "BUG-0854", g_adventure_fix, "world: no campaign save and no quit message from the mod while an adventure is played");
static bool g_adventure_load_fix = true;
COOP_FIX("world.adventure_load", "BUG-1968", g_adventure_load_fix, "world: wait for an adventure to end before loading a campaign");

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

// BUG-1413: a Save the game drops is posted again once it takes one. Since BUG-1365 the mod's own saves wait for the
// game's Save handler to take them; a save the player asks for itself (the pause menu's Save, 0x1CD20F0 posted by the
// game's UI as save_game does) within ~1.5 s after one of the mod's (a world share for a joining guest, an autosave)
// was still dropped without a word (lab 20261121-003202, twoinst.session_restart: store writes 2 -> 2). The handler
// (SporeCoop::SaveGame_MessageHandler, hooked: it only looks) sees the message the game will drop now (its save clock
// runs or SaveGame_Allowed is 0, as save_may_start) and remembers it; resave_tick posts the save again through
// save_game (its blockers and the box watch as for every save of the mod) as soon as the game takes one, for up to 30 s
// and 5 times per dropped request. Off: dropped (0.7.16).
static bool g_resave_fix = true;
COOP_FIX("world.save_retry", "BUG-1413", g_resave_fix,
         "world: a save the game drops (the player's own save right after one of the mod's, its last save still finishing) is posted again once the game takes one");
// BUG-2259 (W2-41): SaveGame_MessageHandler (EP1 0x00B29960) handles kSilentSaveMsg = 0x0689C9B9
// (0x00B29E45..0x00B2A200) synchronously via IMessageManager::MessageSend (vt +0x14, 3 args), running the same
// Space planet-context guard, star-record update, cGamePersistenceManager::SaveGame(name, 1) (savestrip runs
// identically), and post-save flush (0x00B28890) while skipping the 1000 ms delay, skipping cGameTimeManager::Pause,
// and at 0x00B2A1B5 skipping ShowMessageBox completely when data != nullptr. Always invoked outside Present().
static bool g_silent_save_fix = true;
COOP_FIX("world.silent_save", "BUG-2259", g_silent_save_fix,
         "world: use native silent save (0x0689C9B9) outside Present for world shares and autosaves without pausing or showing a saved modal");
constexpr uint32_t kSaveMsg = 0x1CD20F0u;
constexpr uint32_t kSilentSaveMsg = 0x0689C9B9u;
// Static non-null token passed as data to MessageSend(0x0689C9B9, &g_silent_save_token, nullptr).
// Verified against SporeApp.exe: neither MessageSend (0x008854A0) nor SaveGame_MessageHandler (0x00B29E45..0x00B2A200)
// dereferences data (only cmp [esp+0x44], 0 at 0x00B2A1B5). The 4-slot MSVC IRefCounted/Object vtable
// [scalar_dtor(ret 4), AddRef(ret 0), Release(ret 0), Cast(ret 4)] makes it crash-proof even if any listener inspects it.
struct SilentSaveToken {
    const void* const* vtable;
    int32_t refcount;
};
static void* SK_THISCALL silent_tok_dtor(void* self, uint32_t) { return self; }
static int SK_THISCALL silent_tok_ref(void*) { return 1; }
static void* SK_THISCALL silent_tok_cast(void*, uint32_t) { return nullptr; }
static const void* const kSilentSaveTokenVt[4] = {
    (const void*)&silent_tok_dtor,
    (const void*)&silent_tok_ref,
    (const void*)&silent_tok_ref,
    (const void*)&silent_tok_cast,
};
static SilentSaveToken g_silent_save_token = {kSilentSaveTokenVt, 1};
static bool g_silent_save_queued = false;
static unsigned g_silent_saves_ok = 0, g_silent_saves_fail = 0;
extern uint64_t g_silent_save_done_at;
using SaveHandler_t = bool(SK_THISCALL*)(void*, uint32_t, void*);
static SaveHandler_t o_SaveHandler;
static uint64_t g_resave_since, g_resave_next; // a dropped save waits since (tick count; 0 none), the next try
static int g_resave_tries;
static uint32_t g_resave_mode; // the game mode the dropped save was asked in (a quit after it: not made in the menu)
static uint64_t g_resave_autosave_req; // BUG-2144: preserve autosave token if BUG-1413 reposts a dropped autosave
unsigned g_saves_dropped, g_saves_reposted, g_saves_lost; // tests (coop.save box)
static bool g_save_allowed_fix_on();
static bool SK_THISCALL h_SaveHandler(void* self, uint32_t msg, void* data)
{
    pause_guard::ScopedSaveGame save_pause_allow; // BUG-2034: NEVER suppress SaveGame_MessageHandler's 0x4BF38A7 pause
    if (msg == kSaveMsg) {
        uint64_t now_ms = GetTickCount64();
        bool drops = !save_may_start(); // (the game's own +0x45 condition is left to it)
        uint64_t popped_req = 0;
        bool ours = g_save_req_tracker.on_handler(now_ms, drops, popped_req, false);
        if (drops) {
            g_saves_dropped++;
            if (g_resave_fix && !(ours && !g_save_allowed_fix_on()) && !g_resave_since && g_resave_tries < 5) {
                g_resave_since = now_ms;
                g_resave_next = g_resave_since + 100;
                g_resave_mode = game::mode_id();
                g_resave_autosave_req = popped_req;
                H->log(M, SK_INFO, "world: the game drops a Save now (its last save is still finishing): it is made again "
                                   "as soon as the game takes one (BUG-1413)");
            }
        } else {
            g_resave_tries = 0;
            g_save_gen++; // BUG-0869: player or mod save accepted by the game
        }
    } else if (msg == kSilentSaveMsg) {
        uint64_t now_ms = GetTickCount64();
        bool drops = false;
        if (game::mode_id() == modes::kSpace) {
            uintptr_t ctx = H->sym("Simulator::GetCurrentContext");
            if (ctx && skg::cdecl_call<int>(ctx) == 0)
                drops = true;
        }
        const bool ours = (data == (void*)&g_silent_save_token);
        if (ours) {
            uint64_t popped_req = 0;
            g_save_req_tracker.on_handler(now_ms, drops, popped_req, true);
        } else {
            g_save_req_tracker.on_external_handler(drops);
        }
        if (!drops)
            g_save_gen++;
        const uint64_t writes_before = g_host_save_writes;
        const bool ret = o_SaveHandler(self, msg, data);
        if (ours) {
            // EP1 0x00B2A1BA / 0x00B2A1C7: [self + 0x46] is 0 on SaveGame+flush success, 1 on failure.
            const bool failed_flag = skg::readable((const uint8_t*)self + 0x46, 1) &&
                                     *(const uint8_t*)((const uint8_t*)self + 0x46) != 0;
            const bool wrote_ok = !drops && !failed_flag && g_host_save_writes > writes_before;
            g_save_req_tracker.on_silent_finished(wrote_ok);
            if (wrote_ok) {
                g_silent_save_done_at = GetTickCount64();
                g_silent_saves_ok++;
            } else {
                g_silent_saves_fail++;
                H->log(M, SK_WARN,
                       "world: silent save 0x0689C9B9 did not complete (drops=%d failed=%d wrote=%d, BUG-2259)",
                       (int)drops, (int)failed_flag, (int)(g_host_save_writes > writes_before));
            }
        }
        return ret;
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
        g_resave_autosave_req = 0;
        H->log(M, SK_WARN, "world: a save the game dropped could not be made again (%s, BUG-1413)",
               left ? "the game left that mode first: a quit right after the save" : "30 s");
        return;
    }
    if (now < g_resave_next || !save_may_start())
        return;
    g_resave_next = now + 250;
    std::string err;
    if (save_game(err, g_resave_autosave_req)) {
        g_saves_reposted++;
        g_resave_tries++;
        H->log(M, SK_INFO, "world: the dropped save is made now, %.1f s later (BUG-1413)", (now - g_resave_since) / 1000.0);
        g_resave_since = 0;
        g_resave_autosave_req = 0;
    } // else (an editor opens, the last box is still up, a planet in Space): later
}

static void install_save_hook()
{
    if (uintptr_t a = H->sym("SporeCoop::SaveGame_MessageHandler"))
        if (H->hook_create(M, (void*)a, (void*)h_SaveHandler, (void**)&o_SaveHandler) != 0)
            o_SaveHandler = nullptr;
}

// BUG-1672 (#3, #5): Release-mode cGamePersistenceManager::LoadGame epoch bump & App::cCheatManager::ProcessLine guard
static bool g_fix_load_game_epoch = true;
COOP_FIX("core.load_game_epoch", "BUG-1672", g_fix_load_game_epoch,
         "world: bump world_id stage epoch on direct LoadGame in release mode so same-stage reloads fire kWorldChange");
static bool g_fix_guest_cheat_guard = true;
COOP_FIX("core.guest_cheat_guard", "BUG-1672", g_fix_guest_cheat_guard,
         "world: block gameplay-mutating console cheats on connected guests and sync host setConsequenceTrait");
static double g_load_started_at = -1000;
static uint32_t g_load_game_bumps = 0;
static uint32_t g_cheats_blocked = 0;
static bool g_cheat_is_guest = false;
static bool g_cheat_is_host = false;

using LoadGame_t = uintptr_t(SK_THISCALL*)(void*, const void*);
static LoadGame_t o_LoadGame = nullptr;
static uintptr_t SK_THISCALL h_LoadGame(void* self, const void* params)
{
    if (!game::on_main())
        return o_LoadGame(self, params);
    g_load_started_at = H ? H->time_seconds() : 0.0;
    uintptr_t ret = o_LoadGame(self, params);
    if (g_fix_load_game_epoch && (ret & 0xFFu)) {
        auto& tr = world_id::tracker();
        if (tr.cur.open()) {
            tr.count = 0xFFFFFFFFu;
            g_load_game_bumps++;
            if (H)
                H->log(M, SK_INFO, "world: LoadGame succeeded, armed immediate kWorldChange epoch bump #%u (BUG-1672)",
                       g_load_game_bumps);
        }
    }
    return ret;
}

using ProcessLine_t = uint8_t(SK_THISCALL*)(void*, const char*);
static ProcessLine_t o_ProcessLine = nullptr;
static uint8_t SK_THISCALL h_ProcessLine(void* self, const char* line)
{
    if (!game::on_main())
        return o_ProcessLine(self, line);
    if (line && modsdk_hooks::has_hooks(SC_HOOK_CHEAT_COMMAND)) {
        const char* p = line;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
            ++p;
        const char* cmd_start = p;
        while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ';')
            ++p;
        std::string cmd(cmd_start, static_cast<size_t>(p - cmd_start));
        while (*p == ' ' || *p == '\t')
            ++p;
        std::string args(p);
        ScEvCheatCommand ev{};
        ev.struct_size = sizeof(ev);
        ev.peer_id = modsdk_hooks::event_peer_id_now();
        ev.is_host = modsdk_hooks::is_host_now() ? 1u : 0u;
        ev.is_remote = 0u;
        ev.command = cmd.c_str();
        ev.args = args.c_str();
        if (modsdk_hooks::dispatch(SC_HOOK_CHEAT_COMMAND, &ev) == SC_HOOK_BLOCK)
            return 0;
    }
    if (g_fix_guest_cheat_guard && g_cheat_is_guest && cheat_blocked_for_guest(line)) {
        g_cheats_blocked++;
        if (H)
            H->log(M, SK_INFO, "world: blocked guest console cheat '%s' (#%u, BUG-1672)",
                   cheat_first_word_lower(line).c_str(), g_cheats_blocked);
        if (g_feed)
            g_feed(i18n::tr("Cheat blocked for guest in multiplayer."));
        return 0;
    }
    uint8_t ret = o_ProcessLine(self, line);
    if (g_fix_guest_cheat_guard && g_cheat_is_host && cheat_is_consequence_trait(line))
        history::host_sync_now();
    return ret;
}

static void install_load_and_cheat_hooks()
{
    if (uintptr_t a = H->sym("Simulator::cGamePersistenceManager::LoadGame"))
        if (H->hook_create(M, (void*)a, (void*)h_LoadGame, (void**)&o_LoadGame) != 0)
            o_LoadGame = nullptr;
    if (uintptr_t a = H->sym("App::cCheatManager::ProcessLine"))
        if (H->hook_create(M, (void*)a, (void*)h_ProcessLine, (void**)&o_ProcessLine) != 0)
            o_ProcessLine = nullptr;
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

static void run_silent_save_task(uint32_t expected_mode, uint32_t expected_world)
{
    g_silent_save_queued = false;
    auto abort_req = [&] {
        uint64_t popped = 0;
        g_save_req_tracker.on_handler(GetTickCount64(), true, popped, true);
        g_save_req_tracker.on_silent_finished(false);
    };
    if (game::mode_id() != expected_mode || game::leaving_stage()) {
        abort_req();
        H->log(M, SK_INFO, "world: skipped queued silent save (mode changed %08X -> %08X, BUG-2259)", expected_mode,
               game::mode_id());
        return;
    }
    if (expected_world && modes::current_world() && modes::current_world() != expected_world) {
        abort_req();
        return;
    }
    if ((g_save_blocker && g_save_blocker()) || share_pause_block_reason() ||
        (g_adventure_fix && expected_mode == modes::kScenario) || (g_saved_box_fix && g_saved_box_visible)) {
        abort_req();
        return;
    }
    if (expected_mode == modes::kSpace) {
        uintptr_t ctx = H->sym("Simulator::GetCurrentContext");
        if (ctx && skg::cdecl_call<int>(ctx) == 0) {
            abort_req();
            return;
        }
    }
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm) {
        abort_req();
        return;
    }
    const uint64_t writes_before = g_host_save_writes;
    // Synchronous MessageSend (IMessageManager vt +0x14, 3 args: msgId, data, listener) outside Present().
    skg::vcall<void>(mm, 0x14 / 4, kSilentSaveMsg, (void*)&g_silent_save_token, (void*)nullptr);
    if (!o_SaveHandler) {
        const bool wrote_ok = g_host_save_writes > writes_before;
        g_save_req_tracker.on_silent_finished(wrote_ok);
        if (wrote_ok) {
            g_silent_save_done_at = GetTickCount64();
            g_silent_saves_ok++;
        } else {
            g_silent_saves_fail++;
        }
    }
}

bool save_game(std::string& err, uint64_t autosave_req)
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
    // BUG-1747: never post an automatic/periodic save while Pause Menu, Sporepedia, or Save & Exit modal is up
    if (const char* pwhy = share_pause_block_reason()) {
        err = pwhy;
        return false;
    }
    // BUG-0846: the previous save's box is still up: a new save would take it for its own confirmation
    if (g_saved_box_fix && g_saved_box_visible) {
        err = "waiting for the previous save's \"game saved\" box to close";
        return false;
    }
    if (g_silent_save_queued) {
        err = "a silent save is already queued";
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
    const uint32_t cur_mode = game::mode_id();
    if (cur_mode == 0x1654C05) {
        uintptr_t ctx = H->sym("Simulator::GetCurrentContext");
        if (ctx && skg::cdecl_call<int>(ctx) == 0) {
            err = "leave the planet to save (space stage saves only in a solar system or the galaxy)";
            return false;
        }
    }
    // BUG-2259: prefer native silent save (0x0689C9B9 with non-null token via MessageSend outside Present)
    // unless disabled (world.silent_save off) or explicitly holding the saved box for tests (coop.save hold).
    if (g_silent_save_fix && !g_box_hold && sk_can_run_outside_frame(H)) {
        uint64_t post_ms = GetTickCount64();
        g_saves_posted++;
        g_save_gen++; // BUG-0869: invalidate older Cell warm reconnect receipts immediately on save queue
        g_save_req_tracker.on_posted(autosave_req, post_ms, o_SaveHandler != nullptr, true);
        GetSystemTimeAsFileTime(&g_saved_ft);
        std::string planet;
        bool missing = false;
        std::wstring slot = current_slot(planet, missing);
        g_saved_base = slot.empty() ? 0 : newest_write(slot);
        g_saved_at = post_ms;
        g_silent_save_done_at = 0;
        g_box_seen_at = 0;
        g_silent_save_queued = true;
        const uint32_t cur_world = modes::current_world();
        if (!sk_post_outside_frame(H, [cur_mode, cur_world]() { run_silent_save_task(cur_mode, cur_world); })) {
            g_silent_save_queued = false;
            uint64_t popped = 0;
            g_save_req_tracker.on_handler(post_ms, true, popped, true);
            g_save_req_tracker.on_silent_finished(false);
            err = "failed to schedule silent save outside frame";
            return false;
        }
        return true;
    }
    // MessagePost like the pause menu button (4 arguments, as pushed at 0xE03149): the save then runs
    // in the game's own message processing. A synchronous MessageSend from our frame hook (inside
    // Present) deadlocked DXVK threads.
    vcall<void>(mm, 0x18 / 4, kSaveMsg, (void*)nullptr, (void*)nullptr, 0);
    g_saves_posted++;
    g_save_gen++; // BUG-0869: invalidate older Cell warm reconnect receipts immediately on save post
    uint64_t post_ms = GetTickCount64();
    g_save_req_tracker.on_posted(autosave_req, post_ms, o_SaveHandler != nullptr, false);
    GetSystemTimeAsFileTime(&g_saved_ft);
    std::string planet;
    bool missing = false;
    std::wstring slot = current_slot(planet, missing);
    g_saved_base = slot.empty() ? 0 : newest_write(slot);
    g_saved_at = post_ms;
    g_silent_save_done_at = 0;
    g_box_seen_at = 0;
    g_box_watch_until = g_saved_at + 30000;
    return true;
}

#endif // !WORLD_PENDING_TEST_ONLY && !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_DRAIN_TEST_ONLY)
static bool g_planet_missing; // the last share_now failed because the played planet has no file yet
uint64_t g_silent_save_done_at = 0; // BUG-2259: tick count when silent save 0x0689C9B9 completed a campaign write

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
    uint64_t asked = 0;  // BUG-1294: when the share was asked for (tick count)
    uint64_t posted = 0; // BUG-1294: when the save it goes out with was posted (0: none yet)
    bool wait_said = false;
    bool dead_said = false;  // BUG-1295: logged once
    bool pause_said = false; // BUG-1577: logged once while pause menu / modal dialog is open
};
// BUG-0231: the final failure of a queued share ("cannot share the world"), for the caller's retry
static void (*g_share_failed)(uint8_t peer, uint32_t tag, bool planet_missing);
static std::vector<PendingShare> g_pending;
#endif // !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_PENDING_TEST_ONLY) && !defined(WORLD_DRAIN_TEST_ONLY)
void set_share_failed(void (*f)(uint8_t peer, uint32_t tag, bool planet_missing)) { g_share_failed = f; }
static bool g_fail_next; // tests (coop.worldfix failnext): the next share_now fails once, not as planet-missing
static int g_fail_peer = -1; // tests (coop.worldfix failpeer <id>, BUG-1505): the next share_now to that peer fails once
extern bool g_share_reset_fix;

static std::map<uint8_t, double> g_share_asked; // BUG-0754: host time a share to the peer was asked for
static std::map<uint8_t, uint32_t> g_share_serial; // BUG-1435: shares asked for the peer (any caller)
uint32_t share_serial(uint8_t peer)
{
    auto it = g_share_serial.find(peer);
    return it == g_share_serial.end() ? 0 : it->second;
}
double since_share(uint8_t peer)
{
    auto it = g_share_asked.find(peer);
    return it == g_share_asked.end() ? 1e9 : H->time_seconds() - it->second;
}

bool share_in_flight(uint8_t peer)
{
    for (auto& p : g_pending)
        if (p.peer == peer)
            return true;
    for (auto& o : g_out)
        if (o.peer == peer && !o.done)
            return true;
    return drain_in_flight(peer);
}

static std::map<uint32_t, bool (*)()>& rivals_active_queries()
{
    static std::map<uint32_t, bool (*)()> q;
    return q;
}

void set_rivals_active_query(uint32_t mode, bool (*fn)())
{
    auto& q = rivals_active_queries();
    if (fn)
        q[mode] = fn;
    else
        q.erase(mode);
}

static bool rivals_active_for_mode(uint32_t mode)
{
    auto& q = rivals_active_queries();
    auto it = q.find(mode);
    return it != q.end() && it->second && it->second();
}

void clear_peer_last_share(uint8_t peer) { g_peer_last_share.erase(peer); }

bool share_with(uint8_t peer, std::string& err, bool save_first, uint32_t tag)
{
    update_rivals_editor_tracker();
    uint32_t cur_mode = game::mode_id();
    uint32_t cur_world = modes::current_world();
    {
        bool cr = (cur_mode == modes::kCreature && creature_rivals::active());
        bool cellr = (cur_mode == modes::kCell && cellsync::rivals_active());
        bool triber = (cur_mode == modes::kTribe && tribe_rivals::active());
        bool civr = (cur_mode == modes::kCiv && rivals_active_for_mode(modes::kCiv));
        creature_rivals_logic::EditorShareQuery q{};
        q.fix_enabled = g_editor_no_reload_fix;
        q.rivals_active = cr || cellr || triber || civr;
        q.is_manual_share = (tag == 0);
        q.same_stage_editor = g_rivals_ed_return_on && cur_mode == g_rivals_ed_return_mode;
        q.is_stage_transition = g_rivals_ed_in_editor || (g_rivals_ed_return_on && cur_mode != g_rivals_ed_return_mode);
        q.world_changed = !g_rivals_ed_return_on || cur_world == 0 || cur_world != g_rivals_ed_return_world;
        auto it = g_peer_last_share.find(peer);
        q.peer_already_in_world = (it != g_peer_last_share.end() && it->second.tag == tag &&
                                   it->second.mode == cur_mode && it->second.world == cur_world);
        // CORE-02: check peer mode/world across all Rivals stages (not only Creature) so peers in Galaxy Menu
        // or another stage/world are always recovered during the post-editor window.
        q.peer_needs_recovery = coop_core::peer_needs_world_recovery(peer, cur_mode, cur_world) ||
                                (cr && !creature_rivals::peer_recently_active(peer, 4.5));
        if (creature_rivals_logic::should_skip_editor_world_share(q)) {
            g_editor_share_skipped++;
            H->log(M, SK_INFO,
                   "world: skipped post-editor world share for rival player %u (%s, world %08X, rivals.editor_no_reload, BUG-1566)",
                   peer, modes::mode_name(cur_mode), cur_world);
            return true;
        }
    }
    g_share_asked[peer] = H->time_seconds(); // BUG-0754
    g_share_serial[peer]++;                  // BUG-1435
    if (save_first) {
        for (auto& p : g_pending)
            if (p.peer == peer && p.need_save) {
                p.tag = tag; // the newest caller's share
                return true; // already waiting for a save
            }
        PendingShare ps{peer, 0, true};
        ps.tag = tag;
        ps.asked = GetTickCount64(); // BUG-1294
        g_pending.push_back(ps);
        return true;
    }
    if (share_now(peer, err)) {
        if (tag != 0 && is_stage_mode(cur_mode) && cur_world != 0)
            g_peer_last_share[peer] = {tag, cur_mode, cur_world};
        return true;
    }
    if (!g_planet_missing) {
        g_peer_last_share.erase(peer);
        return false;
    }
    // a new game that was never saved (coop.share, save_before_share=0): save it first; sending
    // the slot without its file sent an older planet of the host
    err.clear();
    return share_with(peer, err, true, tag);
}

bool save_busy()
{
    if (g_silent_save_queued)
        return true;
    uint64_t now = GetTickCount64();
    for (auto& p : g_pending)
        if (!p.need_save && (!g_share_reset_fix || !p.latest || now < p.latest + 5000))
            return true; // saved for a share, not written completely yet (at most 15 s: BUG-0140)
    return g_saved_at && now < g_saved_at + 10000 &&
           !save_confirmed(g_saved_at, g_box_seen_at, g_silent_save_done_at);
}

// BUG-0140: a host that left the session within the 10 s after a share save kept the entry for
// good (only tick(), which runs while hosting, removed it): save_busy() stayed true and coop.cpp
// re-posted every quit message, so the host could not leave the stage. The session end drops the
// shares and transfers that were for its players.
bool g_share_reset_fix = true;

// wave 2 fixes (tests: `coop.worldfix <name> 0` = the old behaviour)
static bool g_drop_peer_fix = true;    // BUG-0166: shares for a player who left are dropped
static bool g_one_save_fix = true;     // BUG-0112: one save for every share that waits at the same time
// BUG-1294 (found by the Lineages fork, PR #196, its BUG-9166): a waiting share joins only a save posted when or after it
// was asked for. `coop.fix world.share_fresh_save off`: any save in flight (0.7.15)
static bool g_share_fresh_fix = true;
static constexpr uint64_t kFreshGapMs = 2000; // BUG-1294: a waiting share's own save, this long after the other share left
static unsigned g_fresh_waits; // shares that waited for their own save
// BUG-1295 (found by the Lineages fork, PR #196, its BUG-9215): a player who joined while the host was on its death
// screen got the world saved with the host's dead avatar and arrived dead at the host's spot ("You were killed in
// battle"). A share that saves first now waits while the host's own creature is dead (2 minutes at most), and the host
// is told every 30 s to respawn. `coop.fix world.join_after_respawn off`: the save at once (0.7.15)
static bool g_respawn_fix = true;
static unsigned g_dead_waits;     // shares that waited for the host's respawn
static uint64_t g_dead_told;
// BUG-1577: an automatic world-share save posted while the host's Pause Menu, Sporepedia, or an explicit game modal
// dialog (such as "Do you want to save your game?" during Save & Exit to Main Menu) is open races with the player's
// own Save & Exit teardown and corrupts the save slot (0x00BA7FA7 LoadGame crash). Hold automatic share queuing and
// share saves until the pause menu / dialog closes. Off (`coop.fix world.share_not_paused off`): saves immediately.
static bool g_share_not_paused_fix = true;
COOP_FIX("world.share_not_paused", "BUG-1577", g_share_not_paused_fix,
         "world: automatic world-share saves wait while the host has the pause menu, Sporepedia, or an exit/modal dialog open");
static unsigned g_pause_share_waits = 0;
static std::map<uint8_t, double> g_pause_wait_logged;
PLAYER_STATE(
    "world.pause_wait_log",
    [](uint8_t id) {
        g_pause_wait_logged.erase(id);
        g_share_asked.erase(id);
        g_share_serial.erase(id);
        drop_drain(id);
    },
    [](uint8_t id) -> size_t {
        size_t dr = 0;
        for (const auto& d : g_drain)
            if (d.peer == id)
                dr++;
        return g_pause_wait_logged.count(id) + g_share_asked.count(id) + g_share_serial.count(id) + dr;
    });
SESSION_STATE(
    "world.pause_wait_log_sess", nullptr,
    [] {
        g_pause_wait_logged.clear();
        g_share_asked.clear();
        g_share_serial.clear();
    },
    []() -> size_t { return g_pause_wait_logged.size() + g_share_asked.size() + g_share_serial.size(); });
const char* share_pause_block_reason()
{
    return share_logic::share_pause_blocker(g_share_not_paused_fix, host_busy::local_ui_pause_why());
}
void note_pause_share_wait(uint8_t peer, const char* why)
{
    double now = H ? H->time_seconds() : 0.0;
    auto it = g_pause_wait_logged.find(peer);
    if (it != g_pause_wait_logged.end() && now - it->second < 10.0)
        return;
    g_pause_wait_logged[peer] = now;
    g_pause_share_waits++;
    if (H && M)
        H->log(M, SK_INFO, "world: holding automatic world share for player %u while %s (BUG-1577)", peer,
               why ? why : "paused");
}
static bool host_dead_now()
{
    if (!game::in_creature_stage())
        return false;
    void* av = game::avatar();
    return av && (game::is_dead(av) || game::health(av) <= 0.f); // (the caption may wait with the flag already off)
}
static bool g_editor_load_fix = true;  // BUG-0157: a queued load never starts inside an editor
// BUG-1537: Terrain::cTerrainSphere builds planet heightmaps and nest stamps on D3D9 GPU render targets. A guest cold
// load started while the window was minimized (Present stopped, followed by 3 D3D9 device Resets mid-load) dropped
// nest-stamped terrain 1.3-3.0 m below the host's (flooded lowlands and sea-monster kills on host dry land). Now a
// queued load waits in the galaxy menu while the window is minimized or the D3D9 device is lost / settling after a
// Reset. Off (`coop.fix world.load_active_device off`): loads immediately regardless of device state (0.7.16/0.7.17).
static bool g_active_device_fix = true;
COOP_FIX("world.load_active_device", "BUG-1537", g_active_device_fix,
         "world: a queued world load waits while the game window is minimized or the D3D9 device is lost or resetting, so planet terrain builds on an active device");
static bool g_device_lost = false;
static double g_device_reset_at = -100.0;
static bool g_test_device_busy = false; // tests (BUG-1537, `coop.worldfix devbusy 1|0`)
static unsigned g_device_load_waits = 0;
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
    HWND w = H ? (HWND)H->game_window() : nullptr;
    bool iconic = w && IsIconic(w);
    bool coop_ok = true;
    if (void* dev = H ? H->d3d_device() : nullptr; dev && skg::readable(dev, 4)) {
        void** vt = *(void***)dev;
        if (vt && skg::readable(vt + 3, 4) && vt[3]) {
            typedef HRESULT(WINAPI* TestCoopFn)(void*);
            coop_ok = ((TestCoopFn)vt[3])(dev) == S_OK;
        }
    }
    return share_logic::load_device_blocker(g_active_device_fix, g_test_device_busy, iconic, g_device_lost, coop_ok,
                                            now, g_device_reset_at);
}
COOP_FIX("core.share_reset", "BUG-0140", g_share_reset_fix, "world: the session end drops the shares and transfers of its players");
COOP_FIX("world.share_drop_peer", "BUG-0166", g_drop_peer_fix, "world: shares for a player who left are dropped");
COOP_FIX("world.share_one_save", "BUG-0112", g_one_save_fix, "world: one save for every share that waits at the same time");
COOP_FIX("world.join_after_respawn", "BUG-1295", g_respawn_fix, "world: a world share waits while the host's creature is dead (2 minutes at most), so a joining player does not arrive dead");
COOP_FIX("world.share_fresh_save", "BUG-1294", g_share_fresh_fix, "world: a share goes out with another share's save only when that save was made after the share was asked for");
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
// every game then has the ground any later load gives.
static bool g_reload_due;     // set by the stage change, done after the next share save went out
static uint32_t g_host_reloads;
void host_reload_after_share() { g_reload_due = true; }
uint32_t host_reloads() { return g_host_reloads; }
// BUG-1054: the reload is due for the world of the live change only. A session that ended before the share went out
// left it set: after the host loaded another game, its first share of a later session loaded the host's game again
// (an unexpected reload a few seconds after a guest joined). Reset when the world changes (lifecycle.h); a session end
// in the same live world keeps it (that world's ground still differs from the share save's, BUG-0332).
// Off (`coop.fix tribe.host_reload_reset off`): kept until a share goes out (0.7.13).
static bool g_reload_reset_fix = true;
COOP_FIX("tribe.host_reload_reset", "BUG-1054", g_reload_reset_fix, "tribe: the host's reload after the live Tribe change is forgotten when the host's world changes before its share went out");
// CORE-13 (BUG-1505): the reload ran only when a share succeeded and nothing was pending after it. A guest that left with
// its share still pending (erased by the leave loop) or a last share that failed left it due although other guests
// had loaded the save: the host kept the live ground they do not have (BUG-0332) until a later share. On: once a share
// of this reload went out, the reload runs when nothing is pending any more, whatever ended the last one. Off
// (`coop.fix world.reload_after_any off`): 0.7.16.1
static bool g_reload_any_fix = true;
COOP_FIX("world.reload_after_any", "BUG-1505", g_reload_any_fix,
         "world: the host's reload after the live Tribe change also runs when the last pending share failed or its "
         "guest left");
static bool g_reload_shared; // a share went out while the reload was due
WORLD_STATE("world.host_reload", &g_reload_reset_fix, [] { g_reload_due = false; g_reload_shared = false; },
            []() -> size_t { return g_reload_due ? 1 : 0; });
// BUG-0332: from the reload's start until the host plays Tribe again (at most 60 s): the guests are told why the
// host left (PF_RESYNC), not "left for the main menu"
static double g_reload_at = -1;
static bool g_reload_left;
// BUG-0332: the host loads its own share save (it went out), as the guests did
static void host_reload_now()
{
    g_reload_due = false;
    g_reload_shared = false;
    std::string planet, lerr;
    bool miss = false;
    std::wstring slot = game::mode_id() == modes::kTribe ? current_slot(planet, miss) : std::wstring();
    if (!slot.empty() && !planet.empty() && !miss) {
        // BUG-2029: warn guests before the slow Host Tribal reload so their timeout widens to kLongWaitMs (flushes now).
        coop_core::host_busy_long_wait("tribe host reload");
        if (load_slot(slot, planet, lerr, std::string())) {
            g_host_reloads++;
            g_reload_at = H->time_seconds();
            g_reload_left = false;
            H->log(M, SK_INFO, "world: the host loads its own share save of the new Tribe stage (%s), as the guests do: "
                   "one ground for everybody (BUG-0332)", planet.c_str());
        } else {
            H->log(M, SK_WARN, "world: the host could not load its own Tribe share save (%s)", lerr.c_str());
        }
    } else {
        H->log(M, SK_WARN, "world: the host could not load its own Tribe share save (%s)", lerr.c_str());
    }
}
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
// went down to the planet). The share's clock restarts at every mode or place
// change, and a share without its box is stale unless a file of the slot is newer than the newest
// one before the save was posted (the 2 s slack let the previous save's files pass).
// BUG-0301: the place above is coop.cpp's g_world, updated after world::tick in the frame: in the
// frame the host's ship left its home planet the game's context (Simulator::GetCurrentContext, read
// by save_game) already said "solar system" while the place still said "planet, settled for 80 s",
// and the share save went out in that frame (the guests' ships went down to the planet, BUG-0287
// again). The Space context, read in the same frame as the save, restarts the settle clock too.
COOP_FIX("world.load_in_editor", "BUG-0157", g_editor_load_fix, "world: a queued load never starts inside an editor");
COOP_FIX("world.busy_slot", "BUG-0035", slotfs::g_busy_fix, "world: a received world never moves or overwrites the slot being played");
COOP_FIX("world.slot_match", "BUG-0087", slotfs::g_match_fix, "world: a received world goes only into its own host's co-op slot");
COOP_FIX("world.write_check", "BUG-0105", slotfs::g_write_fix, "world: a world whose files could not be written is not loaded");
COOP_FIX("world.slot_fallback", "BUG-0254", slotfs::g_fallback_fix, "world: a slot that cannot be replaced (a file in use) gives way to another slot");
COOP_FIX("world.staged_move", "BUG-0848", slotfs::g_staged_move_fix, "world: the received world's final folder move is tried again for 1.5 s when a file in it is held for a moment (Windows error 5 / 32)");
COOP_FIX("world.share_complete", "BUG-0847", slotfs::g_collect_fix, "world: a share whose save files cannot all be read completely fails and is tried again (off: the unreadable files are left out)");
COOP_FIX("world.copy_own_save", "BUG-1434", slotfs::g_own_fix, "world: a co-op copy of another player's world that you saved in alone or as the host is your own: a later share never replaces, deletes or tidies it");
COOP_FIX("world.tmp_cleanup", "BUG-0254", slotfs::g_cleanup_fix, "world: leftovers of interrupted world writes are tidied (under a mutex)");
// BUG-1434 (0.7.17 WP-W1): a share sends the played planet's file and the galaxy's own files, not the slot's other
// planets (share_logic.h); only to a guest with world 1.1 or newer (g_planet_only_probe, coop.cpp). Off: the whole slot.
static bool g_share_planet_fix = true;
COOP_FIX("world.share_planet", "BUG-1434", g_share_planet_fix, "world: a share sends only the played planet (and the galaxy's files), not the host's other planets: a guest's copy holds no old games of the host");
static bool (*g_planet_only_probe)(uint8_t peer);
void set_planet_only_probe(bool (*probe)(uint8_t peer)) { g_planet_only_probe = probe; }
static unsigned g_planet_shares, g_planets_left_out; // tests (BUG-1434): shares of one planet, other planets left out
static unsigned g_share_saves;         // saves posted for shares (tests)
static unsigned g_collect_failures;    // tests (BUG-0847): shares refused because a save file could not be read
// BUG-0284: the game's own reset for the galaxy menu (0xB32C30) clears the player's record
// (SpacePlayerData: empire id, cached cEmpire*, colonies) before it reads the slot's stars. A game
// fault while the stage was left (a tribe citizen's WalkTo, handled by the game's own exception
// handler) cut that reset short, so the menu still held the old world's empire; our load then read
// the stars of another slot, the star manager wrote stars.db back and asked for the player's home
// planet: the old planet id indexed a star of the new galaxy without planets (null read in
// cStarRecord::GetPlanetRecord). A load from the menu first clears a player record left there.
static unsigned g_menu_player_cleared; // tests
static unsigned g_shares_dropped;      // shares dropped because their player left (tests)
static unsigned g_loads_dropped;       // guest: queued loads dropped at a session end (tests)
static unsigned g_loads_held;          // guest: queued loads moved behind an editor (tests)

void reset_shares()
{
    reset_rivals_editor_tracker();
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
static void refresh_slot_watch_base();

void on_session_end()
{
    g_cheat_is_guest = false;
    g_cheat_is_host = false;
    // BUG-1793 (GAW-14): refresh g_sw.base on session end so a co-op save completed just before
    // leaving is never misclassified as a new solo own save on the next 1s slot_tick.
    refresh_slot_watch_base();
    drop_share_loads();
}
LIFECYCLE_HOOK("world.session", lifecycle::kSessionEnd, -12, [](const lifecycle::Ctx&) { on_session_end(); }, false); // C2 (BUG-1141): end_session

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

bool share_now(uint8_t peer, std::string& err)
{
    std::string cur_planet;
    std::wstring slot = current_slot(cur_planet, g_planet_missing);
    if (g_fail_next || g_fail_peer == (int)peer) { // tests: a failure other than "planet file missing" (BUG-0231)
        g_fail_next = false;
        g_fail_peer = -1;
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
    // BUG-1434: the played planet only (a menu share: cur_planet empty, the slot as it is)
    if (g_share_planet_fix && !cur_planet.empty()) {
        bool one = g_planet_only_probe && g_planet_only_probe(peer);
        size_t n = one ? share_logic::keep_played(o.files, cur_planet) : 0;
        if (one) {
            g_planet_shares++;
            g_planets_left_out += (unsigned)n;
        }
        if (n)
            H->log(M, SK_INFO, "world: sharing %s alone: %u other planet(s) of the slot left out (BUG-1434)", cur_planet.c_str(),
                   (unsigned)n);
        else if (!one)
            H->log(M, SK_INFO, "world: player %u has an older mod (world below 1.%u): the whole slot goes (BUG-1434)", peer,
                   (unsigned)share_logic::kMinor);
    }
    uint32_t crc = 0, total = 0;
    for (auto& f : o.files) {
        crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
        crc = net::crc32_update(crc, f.data.data(), f.data.size());
        total += (uint32_t)f.data.size();
    }
    o.world_id = crc;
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
    net::WorldOffer off;
    off.world_id = crc;
    off.total_size = total;
    off.file_count = (uint16_t)o.files.size();
    off.planet = o.planet;
    if (g_warm_reconnect_fix && game::mode_id() == modes::kCell && !cur_planet.empty()) {
        uint64_t receipt = next_resume_receipt();
        world_resume::HostEntry e;
        e.receipt = receipt;
        e.slot_key = canonical_slot_key(slot, cur_planet);
        e.world_id = modes::current_world();
        e.stage_epoch = game::stage_epoch(modes::kCell);
        e.slot_mtime = newest_write(slot);
        e.save_gen = g_save_gen;
        int food = 0;
        if (cellsync::food_total(food))
            e.food_total = food;
        e.transfer_world_id = o.world_id;
        if (e.world_id != 0 && e.stage_epoch != 0 && e.slot_mtime != 0) {
            g_host_ledger.record(e);
            o.resume_receipt = receipt;
            H->log(M, SK_INFO,
                   "world: issued Cell warm reconnect receipt %016llX for player %u (world %08X, epoch %u, mtime %llu, save_gen %llu, food %d, BUG-0869)",
                   (unsigned long long)receipt, peer, e.world_id, e.stage_epoch, (unsigned long long)e.slot_mtime,
                   (unsigned long long)e.save_gen, e.food_total);
        }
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
            release_out(q);
            H->log(M, SK_INFO, "world: the transfer to player %u is replaced by a newer one", peer);
        }
    g_out.push_back(std::move(o));
    // offer is sent by tick() so it is ordered before the files
    (void)off;
    return true;
}

bool try_warm_resume(net::Session& s, uint8_t peer, uint64_t receipt, const std::string& peer_name)
{
    world_resume::HostQuery q;
    q.enabled = g_warm_reconnect_fix;
    q.mode = game::mode_id();
    q.world_id = modes::current_world();
    q.stage_epoch = game::stage_epoch(modes::kCell);
    q.save_gen = g_save_gen;
    q.save_in_flight = save_busy() || save_pending();
    if (q.mode == modes::kCell) {
        std::string cur_planet;
        bool miss = false;
        std::wstring slot = current_slot(cur_planet, miss);
        if (!slot.empty() && !miss && !cur_planet.empty()) {
            q.slot_key = canonical_slot_key(slot, cur_planet);
            q.slot_mtime = newest_write(slot);
        }
        int cur_food = 0;
        if (cellsync::rivals_active() && cellsync::food_total(cur_food)) {
            q.check_food_tier = true;
            q.cur_food_total = cur_food;
        }
    }
    auto res = g_host_ledger.validate(receipt, q);
    if (!res.ok) {
        g_warm_fallbacks++;
        H->log(M, SK_INFO,
               "world: warm reconnect for player %u (%s) receipt %016llX rejected (%s): falling back to full world transfer (BUG-0869)",
               peer, peer_name.c_str(), (unsigned long long)receipt, world_resume::reason_name(res.reason));
        return false;
    }
    world_resume::WorldDone done;
    done.world_id = res.entry->transfer_world_id;
    done.has_receipt = true;
    done.resume_receipt = receipt;
    done.flags = world_resume::kFlagResumed;
    net::Writer w;
    done.write(w);
    if (!s.send_reliable_to(peer, net::MSG_WORLD_DONE, w)) {
        g_warm_fallbacks++;
        return false;
    }
    g_warm_resumes++;
    H->log(M, SK_INFO,
           "world: warm reconnect accepted for player %u (%s) receipt %016llX (world %08X, epoch %u, mtime %llu, save_gen %llu, BUG-0869): skipped MSG_WORLD_OFFER",
           peer, peer_name.c_str(), (unsigned long long)receipt, q.world_id, q.stage_epoch,
           (unsigned long long)q.slot_mtime, (unsigned long long)q.save_gen);
    return true;
}

static std::string normalize_addr(const std::string& addr)
{
    net::Endpoint ep;
    std::string err, name;
    if (net::Endpoint::parse_numeric(addr, net::kDefaultPort, ep, err, &name))
        return ep.str();
    return "";
}

uint64_t resume_receipt_for_join(const std::string& addr)
{
    std::string norm = normalize_addr(addr);
    g_join_raw_addr = addr;
    g_join_resolved_addr = norm;
    uint64_t r = g_guest_resume.receipt_for_join(g_warm_reconnect_fix, norm, addr, game::mode_id(),
                                                 game::stage_epoch(modes::kCell), modes::current_world());
    if (r != 0)
        H->log(M, SK_INFO, "world: attaching Cell warm reconnect receipt %016llX to HELLO (BUG-0869)",
               (unsigned long long)r);
    return r;
}

// Every load runs from the galaxy menu, outside the frame, once the menu has settled (see load_slot)
struct ViaMenu {
    bool on = false;
    std::wstring slot;
    std::string planet;
    double since = 0, posted = 0;
    bool share = false; // a received world (not the player's own coop.load)
    std::string host;
    bool dev_wait_told = false; // BUG-1537: logged once per queued load while device is inactive
    uint64_t dispatch = 0;      // BUG-1980: reserved for the callback outside Present
    double cine_end_at = 0;     // BUG-2259 (W2-40): timestamp when stuck cinematic end was posted outside Present
};
static ViaMenu g_via_menu;
static share_logic::LoadDispatch g_dispatched_load;
static bool g_load_dispatch_fix = true;
COOP_FIX("world.load_dispatch", "BUG-1980", g_load_dispatch_fix,
         "world: a queued campaign load still belongs to its session until it starts");

// A load waits through an editor or an adventure (host: "" for the player's own coop.load).
struct Deferred {
    bool on = false;
    std::wstring slot;
    std::string planet, host;
    double back_since = 0;
};
static Deferred g_deferred;
static const double kStageSettle = 3.0;
// the galaxy menu's settle before a queued load (s); tests (BUG-1435, `coop.worldfix menusettle <s>`): a slow PC's
// menu pass (the players' report took 5.2-5.4 s from the stage to the load, the lab ~4 s)
static double g_menu_settle = 3.0;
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
    uint32_t m = game::mode_id();
    bool stuck = cm && (in_stage(m) || m == modes::kScenario) && *(uint32_t*)(cm + kCineState) &&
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

// BUG-1218: the start-up video (Movie::MovieSystem: the EA / Maxis logos, then the big SPORE logo over a starfield) is
// still playing when a load leaves the galaxy menu within ~16 s of it (a guest that joins from its menu at once, a
// host's quick load): the video's layer (DrawLayer) is drawn over the stage under the HUD until the video ends, and
// its end (StopMovie, which posts 0x49731AD: the menu's GGE_intro, refused outside the menu by BUG-0626) comes only
// then. In a stage the video is stopped as its own end stops it. Off (`coop.fix world.menu_movie off`): it plays on.
static bool g_menu_movie_fix = true;
COOP_FIX("world.menu_movie", "BUG-1218", g_menu_movie_fix,
         "world: the start-up video (the SPORE logo) left playing by a quick load from the menu is stopped in the stage");
static uint32_t g_movies_stopped;
static double g_movie_seen;

static uint8_t* movie_system()
{
    static uintptr_t get = H->sym("Movie::MovieSystem::Get");
    uint8_t* ms = get ? skg::cdecl_call<uint8_t*>(get) : nullptr;
    return ms && skg::readable(ms, 0x38) ? ms : nullptr;
}

// the start-up video plays (MovieIsPlaying: +0x34 the movie object)
bool menu_movie_playing()
{
    uint8_t* ms = movie_system();
    return ms && *(uint32_t*)(ms + 0x34);
}

static void stop_menu_movie(void*)
{
    static uintptr_t stop = H->sym("Movie::MovieSystem::StopMovie");
    uint8_t* ms = movie_system();
    if (!stop || !ms || !*(uint32_t*)(ms + 0x34) || !in_stage(game::mode_id()))
        return;
    skg::thiscall<int>(stop, ms);
    g_movies_stopped++;
    H->log(M, SK_INFO, "world: the start-up video was still playing in the stage (mode %08X): stopped (BUG-1218, %u)", game::mode_id(),
           g_movies_stopped);
}

static void menu_movie_tick()
{
    if (!g_menu_movie_fix || !in_stage(game::mode_id()) || !menu_movie_playing()) {
        g_movie_seen = 0;
        return;
    }
    double now = H->time_seconds();
    if (!g_movie_seen)
        g_movie_seen = now;
    if (g_movie_seen < 0 || now - g_movie_seen < 0.5) // (a stage's first frames: once per sighting)
        return;
    g_movie_seen = -1;
    H->run_outside_frame(stop_menu_movie, nullptr); // (renderer, audio and a UI layout: outside the frame)
}

// BUG-1260: the galaxy menu shows its main menu panel (Galactic Adventures, Sporepedia, Co-op) only once its intro state
// ([GalaxyGameEntry_ptr] +0x1EC) is 6. The start-up video's end (0x49731AD) sets 5 and starts GGE_intro; the intro's end
// (0x44F1189) or a skip (0x66F6B6F) sets 6. A load that left the menu before the video's end (a guest that joins at once,
// a quick load) had the video's end come in the stage: state 5, the intro refused there (BUG-0626), and nothing ever
// ends an intro that never started: back in the galaxy menu the panel stayed hidden for good. Now, in the menu, state 5
// with no cinematic playing gets the game's own skip message (as the intro's skip: state 6, the panel at once, as on
// any later visit of the menu). Off (`coop.fix world.menu_intro_return off`): as 0.7.15.
static bool g_menu_intro_return_fix = true;
COOP_FIX("world.menu_intro_return", "BUG-1260", g_menu_intro_return_fix,
         "world: the galaxy menu shows its main menu panel again after a load that left it before its start-up video ended");
static uint32_t g_intro_returns;
static double g_intro_return_seen;
constexpr uint32_t kMenuIntroSkip = 0x066F6B6Fu; // GalaxyGameEntry_IntroMessages: stop the intro, state 6, post 0x66F8F25

static uint8_t* galaxy_menu()
{
    static uintptr_t gp = H->sym("SporeCoop::GalaxyGameEntry_ptr");
    uint8_t* gge = gp && skg::readable((void*)gp, 4) ? *(uint8_t**)gp : nullptr;
    return gge && skg::readable(gge + 0x1EC, 4) ? gge : nullptr;
}

static void menu_intro_return(void*)
{
    uint8_t* gge = galaxy_menu();
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    if (game::mode_id() != modes::kMenu || !gge || *(uint32_t*)(gge + 0x1EC) != 5 || !cm || *(uint32_t*)(cm + kCineState) ||
        menu_movie_playing())
        return;
    uintptr_t get = H->sym("App::IMessageManager::Get");
    void* mm = get ? skg::cdecl_call<void*>(get) : nullptr;
    if (!mm)
        return;
    skg::vcall<void>(mm, 0x18 / 4, kMenuIntroSkip, (void*)nullptr, (void*)nullptr, 0); // MessagePost, as the game posts it
    g_intro_returns++;
    H->log(M, SK_INFO, "world: back in the galaxy menu with its intro never ended (state 5, no cinematic): skipped, the main "
           "menu panel comes (BUG-1260, %u)", g_intro_returns);
}

static void menu_intro_return_tick()
{
    if (!g_menu_intro_return_fix || game::mode_id() != modes::kMenu) {
        g_intro_return_seen = 0;
        return;
    }
    uint8_t* gge = galaxy_menu();
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    bool stuck = gge && *(uint32_t*)(gge + 0x1EC) == 5 && cm && !*(uint32_t*)(cm + kCineState) && !menu_movie_playing();
    double now = H->time_seconds();
    if (!stuck) {
        g_intro_return_seen = 0;
        return;
    }
    if (!g_intro_return_seen)
        g_intro_return_seen = now;
    if (g_intro_return_seen < 0 || now - g_intro_return_seen < 1.0) // (the menu's first second; once per sighting)
        return;
    g_intro_return_seen = -1;
    H->run_outside_frame(menu_intro_return, nullptr);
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

uint32_t cinematic_id()
{
    uint8_t* cm = (uint8_t*)cinematic_mgr();
    return cm && *(uint32_t*)(cm + kCineState) ? *(uint32_t*)(cm + kCineId) : 0;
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

// BUG-1877: quitting directly from an editor (kEditor / kEdit) to the galaxy menu skips
// GalaxyMenu_SimReset (0xB336E0 only runs it when leaving a simulator stage), leaving stale
// simulator context and faulting in cPlanet_GetPlanetType on the next load.
static bool g_no_editor_quit_fix = true;
COOP_FIX("world.no_editor_quit", "BUG-1877", g_no_editor_quit_fix,
         "world: refuse quit to the galaxy menu while an editor is open (avoids skipping GalaxyMenu_SimReset)");
static unsigned g_editor_quits_refused = 0;

// the game's quit message: saves and leaves any stage for the galaxy menu (in space the planet first)
bool post_quit_to_menu(std::string& err)
{
    uint32_t m = game::mode_id();
    if (g_adventure_fix && m == modes::kScenario) { // BUG-0854
        err = "leave the adventure through its own menu";
        return false;
    }
    if (g_no_editor_quit_fix && (m == modes::kEditor || m == modes::kEdit)) { // BUG-1877
        g_editor_quits_refused++;
        err = "exit the editor first before returning to the galaxy menu";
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

// BUG-1968: a campaign cannot replace a running adventure. Cover the mission, its transitions
// and the Shared Adventure Editor (BUG-1793), even when a load predates the adventure.
static bool defer_campaign_load(uint32_t mode)
{
    return mode == modes::kEditor || mode == modes::kEdit ||
           (mode == modes::kScenario && (g_adventure_load_fix || modes::adventure_sub_mode() == 1));
}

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
    if (mode == modes::kSpace) {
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
    if (!g_via_menu.on)
        return;
    // Before the first menu, load outside the frame. A load under way (kLoad) ends in a stage,
    // which is left first.
    bool other = mode != modes::kMenu && mode != modes::kLoad && !in_stage(mode);
    // BUG-0157: an editor that opened after the load was queued (the player's own, or the own
    // editor after a vote): loading under an open editor crashed the game (see finish). The
    // received world waits like one that arrives in the editor: 2 s after the editor is left.
    if (g_editor_load_fix && defer_campaign_load(mode)) {
        g_deferred = Deferred{true, g_via_menu.slot, g_via_menu.planet, g_via_menu.share ? g_via_menu.host : "", 0};
        g_via_menu = ViaMenu{};
        g_loads_held++;
        H->log(M, SK_INFO, "world: waiting for %s to end before loading %s",
               modes::mode_name(mode), g_deferred.planet.c_str());
        return;
    }
    if (mode == modes::kMenu || other) {
        // the galaxy menu reads the stars of its slot and builds the planets it shows when it opens
        // (terrain spheres that draw their textures in render jobs over many frames): a load from
        // inside Present disposed spheres whose jobs the render frame had already taken, and they
        // were drawn without terrain (docs/re/space.md 8.3). Let the menu settle first.
        if (!other && now - g_menu_since < g_menu_settle)
            return;
        // BUG-1537: wait while the window is minimized or the D3D9 device is lost / settling after a Reset
        if (const char* why = device_load_blocker(now)) {
            g_via_menu.since = now; // keep the load alive while waiting for the player to restore the window
            if (!g_via_menu.dev_wait_told) {
                g_via_menu.dev_wait_told = true;
                g_device_load_waits++;
                H->log(M, SK_INFO, "world: delaying load of %s: %s (BUG-1537)", g_via_menu.planet.c_str(), why);
                g_feed(i18n::tr("waiting for the game window / graphics device before loading the world"));
            }
            return;
        }
        // switching the save folder and starting the load reads files and builds UI: outside the
        // frame (this tick runs inside Present). Own the payload inside the posted task so a second
        // queued load never overwrites an in-flight ViaMenu (BUG-1744) and unload drops cleanly (BUG-2221).
        ViaMenu v_copy = g_via_menu;
        if (g_load_dispatch_fix)
            v_copy.dispatch = g_dispatched_load.post(v_copy.share);
        g_via_menu = ViaMenu{};
        g_menu_since = 0; // a newer request settles again (the mode switches to the load later)
        H->log(M, SK_INFO, "world: loading from %s %.1f s after the request", other ? modes::mode_name(mode) : "the galaxy menu",
               now - v_copy.since);
        sk_post_outside_frame(H, [v = std::move(v_copy)]() {
            if (v.dispatch && !g_dispatched_load.take(v.dispatch))
                return; // Leave or a newer request won while this callback waited
            // The mode can change between Present and this callback. Recheck before
            // switching the save database and keep any newer request ahead of this one.
            if (g_editor_load_fix && defer_campaign_load(game::mode_id())) {
                if (!g_deferred.on && !g_via_menu.on) {
                    g_deferred = Deferred{true, v.slot, v.planet, v.host, 0};
                    g_loads_held++;
                }
                return;
            }
            std::string err;
            if (!load_now(v.slot, v.planet, err))
                g_feed(std::string(i18n::tr("the world could not be loaded: ")) + err);
        });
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
        // BUG-2259 (W2-40): if a cinematic is stuck, end it outside Present before posting quit-to-menu.
        if (cinematic_playing()) {
            if (g_via_menu.cine_end_at == 0.0) {
                g_via_menu.cine_end_at = now;
                sk_post_outside_frame(H, []() { end_cinematic("before leaving the stage for a queued world load"); });
                return;
            }
            if (now - g_via_menu.cine_end_at < 0.5)
                return;
        }
        // BUG-2259 (W2-40): arm box_tick() before posting 0x04715068 so Guest's exit-to-menu native save
        // dialog (0x00B638CD -> MessageSend 0x0689C9B9 with data == nullptr) is dismissed automatically.
        const uint64_t now_ms = GetTickCount64();
        if (g_box_watch_until <= now_ms)
            g_box_seen_at = 0;
        g_box_watch_until = std::max(g_box_watch_until, now_ms + 30000);
        std::string err;
        if (!post_quit_to_menu(err)) {
            g_via_menu = ViaMenu{};
            g_feed(std::string(i18n::tr("the world could not be loaded: ")) + err);
            return;
        }
        g_via_menu.posted = now;
        H->log(M, SK_INFO, "world: leaving the stage to the galaxy menu before loading %s", g_via_menu.planet.c_str());
        return;
    }
    if (now - g_via_menu.since > 60.0) {
        g_via_menu = ViaMenu{};
        game::stage_leave_cancel(); // BUG-0264: the stage stays, its avatar too
        H->log(M, SK_WARN, "world: the game did not go to the galaxy menu, load cancelled");
        g_feed(i18n::tr("the world could not be loaded: the game did not go to the galaxy menu"));
    }
}


// a received world waits while the player is in an editor; loaded once the stage settles after editor exit (BUG-1687 #7)
static void deferred_tick()
{
    if (!g_deferred.on)
        return;
    uint32_t mode = game::mode_id();
    double now = H->time_seconds();
    if (defer_campaign_load(mode) || mode == modes::kLoad || g_via_menu.on ||
        game::leaving_stage() || save_busy()) {
        g_deferred.back_since = 0;
        return;
    }
    if (!g_deferred.back_since) {
        g_deferred.back_since = now;
        return;
    }
    // BUG-1687 (#7): allow the editor exit / avatar rebuild to settle (3 s minimum, up to 15 s while
    // avatar_swap_settling or cinematic is active) so Creature->Tribe loads never race with editor return.
    double waited = now - g_deferred.back_since;
    if (waited < 3.0)
        return;
    if (waited < 15.0 && (creations::avatar_swap_settling(now) || cinematic_playing()))
        return;
    Deferred d = g_deferred;
    g_deferred = Deferred{};
    std::string err;
    std::string what = d.host.empty() ? std::string(i18n::tr("the save"))
                                      : std::string(i18n::tr("the world of ")) + d.host;
    if (load_slot(d.slot, d.planet, err, d.host))
        g_feed(std::string(i18n::tr("loading ")) + what + "...");
    else
        g_feed(what + i18n::tr(" could not be loaded: ") + err);
}

bool load_in_progress(double now)
{
    return load_queued() || (g_load_started_at > 0 && now - g_load_started_at < 30.0);
}

bool recent_share_out(double now)
{
    if (!g_out.empty() || !g_pending.empty())
        return true;
    for (const auto& [peer, t] : g_share_asked)
        if (now - t < 60.0)
            return true;
    return false;
}

static void drop_share_loads()
{
    unsigned n = 0;
    if (g_dispatched_load.cancel_share())
        n++;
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
    // BUG-0869: an unfinished pending load that was dropped cannot arm a receipt, while an already Active
    // Cell receipt is preserved across disconnect/leave so reconnect can reuse the tide pool.
    g_guest_resume.on_session_end(n > 0);
    if (n) {
        g_loads_dropped += n;
        H->log(M, SK_INFO, "world: the session ended: %u queued world load(s) / transfer(s) dropped", n);
    }
}

bool load_queued() { return g_editor_load_fix && (g_via_menu.on || g_deferred.on || g_dispatched_load.pending()); }

// BUG-1434: a guest's copy of the host's world is the host's whole galaxy (old planets too) with the marker
// sporecoop.txt naming the host and the planet. After a role swap a player hosted from that copy (a player report: an old
// planet of the first host's galaxy was started instead of the session's world) and saved its progress there; the next
// share of the first host's world replaced the copy (its old folder deleted) or moved it to Games-sporecoop-backup. Now
// the first save in a copy while this game is not a guest of a session (alone, or hosting from it) marks it as the
// player's own (slotfs::mark_own): later shares leave it where it is (slotfs::g_own_fix). Checked once a second: the
// newest planet file of the slot the save database points to against the newest one seen while a guest (or when the slot
// was first seen this run). The co-op window is told who the copy is from (copy_origin, session_glue's notice).
static struct SlotWatch {
    std::wstring slot;
    slotfs::Marker m;
    uint64_t base = 0; // the newest planet file write seen while a guest or at the first sight
    double next = 0;
    int old_planets = 0; // planet files of the copy other than its marker's planet (0 in a share of one planet)
    bool was_guest = false;
    bool grace_save = false;
} g_sw;
static unsigned g_own_marks; // tests: copies marked as the player's own this run
static std::wstring g_mode_warned_slot; // H1: slot already warned about Rivals/Own-Progress host state reset on role swap
static uint32_t g_handoff_rivals_rev = 0; // GD-67: last Rivals rev persisted to Guest's co-op slot sidecar
static std::string g_handoff_own_prog_sig; // GD-67: last Own-Progress snapshot written to Guest's co-op slot sidecar
static double g_handoff_next_write = 0.0;
static std::wstring g_handoff_rivals_loaded_slot; // GD-67: slot whose sporecoop_rivals.txt was already imported
static std::wstring g_handoff_own_loaded_slot;    // GD-67: slot whose sporecoop_own_progress.txt was already processed
static std::wstring g_handoff_own_slot;
static own_progress::Values g_handoff_own_vals{};
static bool g_handoff_own_pending = false;
static bool g_handoff_own_queued = false;
static double g_handoff_own_stage_since = -1.0;
static bool g_handoff_own_seed_store = false;
static bool g_was_guest_in_slot = false;
SESSION_STATE("world.copy_mode_warn", nullptr,
              [] {
                  g_mode_warned_slot.clear();
                  g_handoff_rivals_rev = 0;
                  g_handoff_own_prog_sig.clear();
                  g_handoff_next_write = 0.0;
                  g_handoff_rivals_loaded_slot.clear();
              },
              []() -> size_t { return g_mode_warned_slot.empty() ? 0 : 1; });

static bool write_slot_sidecar(const std::wstring& path, const uint8_t* data, size_t len)
{
    if (path.empty() || !data || len == 0)
        return false;
    std::wstring tmp = path + L".tmp";
    HANDLE f = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    DWORD written = 0;
    bool ok = WriteFile(f, data, (DWORD)len, &written, nullptr) != 0 && written == (DWORD)len;
    CloseHandle(f);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

static bool read_slot_sidecar(const std::wstring& path, std::vector<uint8_t>& out)
{
    out.clear();
    if (path.empty())
        return false;
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return false;
    LARGE_INTEGER sz{};
    if (!GetFileSizeEx(f, &sz) || sz.QuadPart <= 0 || sz.QuadPart > 65536) {
        CloseHandle(f);
        return false;
    }
    out.resize((size_t)sz.QuadPart);
    DWORD rd = 0;
    bool ok = ReadFile(f, out.data(), (DWORD)out.size(), &rd, nullptr) != 0 && rd == (DWORD)out.size();
    CloseHandle(f);
    if (!ok)
        out.clear();
    return ok;
}

static bool same_slot_path(const std::wstring& a, const std::wstring& b)
{
    return !a.empty() && !b.empty() && _wcsicmp(a.c_str(), b.c_str()) == 0;
}

static bool parse_own_progress_sidecar(const std::wstring& path, own_progress::Values& out)
{
    std::vector<uint8_t> raw;
    if (!read_slot_sidecar(path, raw) || raw.empty())
        return false;
    std::string txt(reinterpret_cast<const char*>(raw.data()), raw.size());
    own_progress::Values v{};
    bool have_mode = false;
    size_t pos = 0;
    while (pos < txt.size()) {
        size_t nl = txt.find_first_of("\r\n", pos);
        std::string line = txt.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = (nl == std::string::npos) ? txt.size() : nl + 1;
        size_t eq = line.find('=');
        if (eq == std::string::npos)
            continue;
        std::string k = line.substr(0, eq);
        std::string val = line.substr(eq + 1);
        char* end = nullptr;
        if (k == "mode") {
            unsigned long mv = strtoul(val.c_str(), &end, 16);
            if (end && end != val.c_str()) {
                v.mode = (uint32_t)mv;
                have_mode = true;
            }
        } else if (k == "dna") {
            float fv = strtof(val.c_str(), &end);
            if (end && end != val.c_str())
                v.dna = fv;
        } else if (k == "bar") {
            float fv = strtof(val.c_str(), &end);
            if (end && end != val.c_str())
                v.bar = fv;
        } else if (k == "level") {
            unsigned long lv = strtoul(val.c_str(), &end, 10);
            if (end && end != val.c_str() && lv <= 16)
                v.level = (uint8_t)lv;
        } else if (k == "food") {
            long iv = strtol(val.c_str(), &end, 10);
            if (end && end != val.c_str())
                v.food = (int32_t)iv;
        } else if (k == "spent") {
            long iv = strtol(val.c_str(), &end, 10);
            if (end && end != val.c_str())
                v.spent = (int32_t)iv;
        }
    }
    if (!have_mode || !own_progress::sane(v))
        return false;
    out = v;
    return true;
}

static void apply_handoff_own_progress_task(void*)
{
    g_handoff_own_queued = false;
    if (!g_handoff_own_pending || g_cheat_is_guest)
        return;
    const own_progress::Values want = g_handoff_own_vals;
    if (game::mode_id() != want.mode || cinematic_playing() || save_busy())
        return;
    own_progress::Values cur;
    if (!own_progress::local_values(cur))
        return;
    if (want.mode == modes::kCell) {
        if (!cellsync::rivals_active() && (want.food != cur.food || want.spent != cur.spent)) {
            if (!cellsync::set_food_and_spent(want.food, want.spent))
                return;
        }
        g_handoff_own_pending = false;
        if (H && M)
            H->log(M, SK_INFO,
                   "world: restored host handoff Cell Own-Progress: food %d -> %d, spent %d -> %d (GD-67)",
                   cur.food, want.food, cur.spent, want.spent);
        return;
    }
    if (want.mode == modes::kCreature) {
        own_progress::CreatureApply a = own_progress::creature_apply(cur.bar, cur.level, want);
        if (a.up > 0)
            game::dna_add_raw(a.up);
        if (std::isfinite(a.bar_write) && !game::set_evolution_bar(a.bar_write))
            return;
        game::dna_set_raw(a.dna);
        if (a.level >= 0) {
            if (!game::set_brain_level(a.level, game::BrainRefresh::Immediate))
                return;
            if (void* av = game::avatar()) {
                float mh = game::max_health(av);
                if (mh > 0.f && game::health(av) > mh)
                    game::set_health(av, mh);
            }
        }
        g_handoff_own_pending = false;
        if (H && M)
            H->log(M, SK_INFO,
                   "world: restored host handoff Creature Own-Progress: DNA %.0f -> %.0f, bar %.0f -> %.0f, brain %d -> %d (GD-67)",
                   cur.dna, want.dna, cur.bar, want.bar, (int)cur.level,
                   a.level >= 0 ? a.level : (int)cur.level);
    }
}

static void handoff_own_progress_tick()
{
    if (g_cheat_is_guest) {
        g_handoff_own_pending = false;
        g_handoff_own_seed_store = false;
        return;
    }
    if (!g_handoff_own_pending && !g_handoff_own_seed_store)
        return;
    const uint32_t m = game::mode_id();
    const std::wstring live_slot = current_db_dir(false);
    if (!live_slot.empty() && !same_slot_path(live_slot, g_handoff_own_slot) && m != modes::kMenu && m != modes::kLoad) {
        g_handoff_own_pending = false;
        g_handoff_own_seed_store = false;
        g_handoff_own_loaded_slot.clear();
        return;
    }
    if (g_handoff_own_pending) {
        if (m == g_handoff_own_vals.mode) {
            const double now = H ? H->time_seconds() : 0.0;
            if (g_handoff_own_stage_since < 0.0)
                g_handoff_own_stage_since = now;
            own_progress::Values cur;
            if (!g_handoff_own_queued && now - g_handoff_own_stage_since >= 1.0 && !cinematic_playing() &&
                !save_busy() && own_progress::local_values(cur)) {
                g_handoff_own_queued = true;
                H->run_outside_frame(apply_handoff_own_progress_task, nullptr);
            }
        } else if (m != 0 && m != modes::kMenu && m != modes::kLoad && m != modes::kEditor && m != modes::kEdit) {
            // Loaded into another stage (e.g. evolved since snapshot): drop stale handoff apply.
            g_handoff_own_pending = false;
            g_handoff_own_seed_store = false;
            g_handoff_own_loaded_slot.clear();
            return;
        }
    }
    if (g_handoff_own_seed_store && !g_handoff_own_pending) {
        pstore::Store* st = store::world();
        uint32_t w = modes::current_world();
        if (st && w != 0) {
            if (!st->get("host", pstore::kRecProgress)) {
                own_progress::Values v = g_handoff_own_vals;
                own_progress::Values live_v;
                if (g_was_guest_in_slot && own_progress::local_values(live_v) && live_v.mode == g_handoff_own_vals.mode)
                    v = live_v;
                if (own_progress::sane(v)) {
                    own_progress::Record rec;
                    rec.world = w;
                    rec.v = v;
                    rec.debt = 0.0f;
                    st->put("host", "", pstore::kRecProgress, own_progress::kStoreVersion, own_progress::encode(rec),
                            store::now_unix());
                    if (H && M)
                        H->log(M, SK_INFO, "world: seeded host Own-Progress store record for world %08X (GD-67)", w);
                }
            }
            g_handoff_own_seed_store = false;
        }
    }
}

// GD-67 (BUG-1817): persist Guest's latest Rivals snapshot (and Own-Progress snapshot if active)
// alongside the Guest's co-op world copy so clicking Continue later to become Host keeps campaign state.
static void persist_guest_handoff_state(const std::wstring& slot, bool force)
{
    if (slot.empty())
        return;
    if (!force && own_world::elsewhere())
        return;
    if (rivals::enabled() &&
        (rivals::config().any_rivals() || rivals::active_in_stage() || rivals::lobby_any_rivals())) {
        uint32_t rev = rivals::handoff_rev();
        if (force || rev != g_handoff_rivals_rev) {
            std::vector<uint8_t> blob = rivals::export_handoff_blob();
            if (!blob.empty() && write_slot_sidecar(slot + L"\\sporecoop_rivals.txt", blob.data(), blob.size()))
                g_handoff_rivals_rev = rev;
        }
    }
    if (own_progress::active() && !own_world::elsewhere() && own_progress::guest_synced()) {
        own_progress::Values v;
        if (own_progress::local_values(v)) {
            char buf[192];
            snprintf(buf, sizeof buf, "mode=%08X\ndna=%.2f\nbar=%.2f\nlevel=%u\nfood=%d\nspent=%d\n",
                     (unsigned)v.mode, v.dna, v.bar, (unsigned)v.level, (int)v.food, (int)v.spent);
            std::string sig(buf);
            if (force || sig != g_handoff_own_prog_sig) {
                if (write_slot_sidecar(slot + L"\\sporecoop_own_progress.txt",
                                       reinterpret_cast<const uint8_t*>(sig.data()), sig.size()))
                    g_handoff_own_prog_sig = std::move(sig);
            }
        }
    }
}

static void append_coop_mode_marker(const std::wstring& slot)
{
    bool is_rivals = rivals::enabled() &&
                     (rivals::config().any_rivals() || rivals::active_in_stage() || rivals::lobby_any_rivals());
    bool is_own_prog = own_progress::active() || settings::get(settings::kSharedDna) == 2;
    if (!is_rivals && !is_own_prog)
        return;
    HANDLE f = CreateFileW((slot + L"\\sporecoop.txt").c_str(), FILE_APPEND_DATA, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    std::string lines;
    if (is_rivals)
        lines += "rivals=1\n";
    if (is_own_prog)
        lines += "own_progress=1\n";
    DWORD written = 0;
    WriteFile(f, lines.data(), (DWORD)lines.size(), &written, nullptr);
    CloseHandle(f);
}

static void read_coop_mode_marker(const std::wstring& slot, bool& has_rivals, bool& has_own_progress)
{
    has_rivals = false;
    has_own_progress = false;
    HANDLE f = CreateFileW((slot + L"\\sporecoop.txt").c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE)
        return;
    char buf[4096];
    DWORD rd = 0;
    bool ok = ReadFile(f, buf, sizeof(buf) - 1, &rd, nullptr) != 0;
    CloseHandle(f);
    if (!ok || rd == 0)
        return;
    buf[rd] = '\0';
    std::string txt(buf, rd);
    has_rivals = txt.find("rivals=1") != std::string::npos;
    has_own_progress = txt.find("own_progress=1") != std::string::npos;
}

static void warn_role_swap_copy_state(const std::wstring& slot_dir, const std::string& orig_host,
                                      bool restored_rivals = false, bool has_own_prog_snap = false)
{
    if (slot_dir.empty() || slot_dir == g_mode_warned_slot)
        return;
    bool has_rivals = false, has_own_prog = false;
    read_coop_mode_marker(slot_dir, has_rivals, has_own_prog);
    if (!has_rivals && !has_own_prog && !restored_rivals && !has_own_prog_snap)
        return;
    g_mode_warned_slot = slot_dir;
    const char* msg = nullptr;
    if (restored_rivals && !has_own_prog && !has_own_prog_snap) {
        msg = i18n::tr(
            "Restored Rivals state (config, Chronicle, relations) from this co-op copy for host handoff.");
    } else if (restored_rivals && (has_own_prog || has_own_prog_snap)) {
        msg = has_own_prog_snap
                  ? i18n::tr(
                        "Restored Rivals state and your Own-Progress snapshot from co-op copy; other players' Own-Progress records still live on the original host's PC.")
                  : i18n::tr(
                        "Restored Rivals state from co-op copy; Own-Progress host records reset when hosting from a co-op copy.");
    } else if (has_own_prog_snap && !has_rivals) {
        msg = i18n::tr(
            "Restored your Own-Progress snapshot from this co-op copy; other players' Own-Progress records still live on the original host's PC.");
    } else if (has_rivals && has_own_prog) {
        msg = i18n::tr(
            "Warning: Rivals and Own-Progress host state lives on the original host's PC and resets when hosting from a co-op copy.");
    } else if (has_rivals) {
        msg = i18n::tr(
            "Warning: Rivals host state (Chronicle, relations, progress) lives on the original host's PC and resets when hosting from a co-op copy.");
    } else {
        msg = i18n::tr(
            "Warning: Own-Progress host records live on the original host's PC and reset when hosting from a co-op copy.");
    }
    if (H && M)
        H->log(M, (restored_rivals || has_own_prog_snap) ? SK_INFO : SK_WARN,
               "world: hosting co-op copy of %s's world (%s, rivals=%d restored_rivals=%d own_progress=%d own_snap=%d): %s",
               orig_host.c_str(), narrow(slot_dir).c_str(), (int)has_rivals, (int)restored_rivals,
               (int)has_own_prog, (int)has_own_prog_snap, msg);
    if (g_feed)
        g_feed(msg);
}

// GD-67: load Rivals and Own-Progress sidecars on any co-op copy entry (Continue button, Galaxy Menu load,
// or hosting directly from an already-loaded co-op slot), guarded per slot against double import or
// overwriting an already-active Rivals session.
static void try_import_handoff_for_slot(const std::wstring& slot_dir, const std::string& orig_host, bool from_continue)
{
    if (slot_dir.empty() || g_cheat_is_guest)
        return;
    bool restored_rivals = false;
    if (g_handoff_rivals_loaded_slot.empty() || !same_slot_path(g_handoff_rivals_loaded_slot, slot_dir)) {
        const bool active_rivals = !from_continue && (rivals::active_in_stage() || rivals::config().any_rivals());
        if (!active_rivals) {
            std::vector<uint8_t> rblob;
            if (read_slot_sidecar(slot_dir + L"\\sporecoop_rivals.txt", rblob) &&
                rivals::import_handoff_blob(rblob)) {
                restored_rivals = true;
                if (H && M)
                    H->log(M, SK_INFO, "world: imported Rivals handoff snapshot from %s (GD-67)",
                           narrow(slot_dir).c_str());
            }
        }
        g_handoff_rivals_loaded_slot = slot_dir;
    }
    bool has_own_snap = false;
    if (g_handoff_own_loaded_slot.empty() || !same_slot_path(g_handoff_own_loaded_slot, slot_dir)) {
        own_progress::Values ov;
        if (parse_own_progress_sidecar(slot_dir + L"\\sporecoop_own_progress.txt", ov)) {
            has_own_snap = true;
            g_handoff_own_slot = slot_dir;
            g_handoff_own_vals = ov;
            g_handoff_own_stage_since = -1.0;
            g_handoff_own_pending = from_continue || !g_was_guest_in_slot;
            g_handoff_own_seed_store = true;
            if (H && M)
                H->log(M, SK_INFO,
                       "world: loaded Own-Progress handoff snapshot from %s (mode=%08X dna=%.0f bar=%.0f lvl=%u food=%d spent=%d apply=%d, GD-67)",
                       narrow(slot_dir).c_str(), (unsigned)ov.mode, ov.dna, ov.bar, (unsigned)ov.level, (int)ov.food,
                       (int)ov.spent, (int)g_handoff_own_pending);
        }
        g_handoff_own_loaded_slot = slot_dir;
    } else if (same_slot_path(g_handoff_own_slot, slot_dir)) {
        has_own_snap = true;
    }
    warn_role_swap_copy_state(slot_dir, orig_host, restored_rivals, has_own_snap);
}

// the "<name>.spo" files of a folder (not snapshot.spo)
static std::vector<std::string> planet_files(const std::wstring& dir)
{
    std::vector<std::string> out;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.spo").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && _wcsicmp(fd.cFileName, L"snapshot.spo") != 0)
            out.push_back(narrow(fd.cFileName));
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return out;
}

static uint64_t newest_planet_write(const std::wstring& dir)
{
    uint64_t best = 0;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW((dir + L"\\*.spo").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return 0;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && _wcsicmp(fd.cFileName, L"snapshot.spo") != 0)
            best = std::max(best, ((uint64_t)fd.ftLastWriteTime.dwHighDateTime << 32) | fd.ftLastWriteTime.dwLowDateTime);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return best;
}

static std::string g_cache_req_host, g_cache_req_planet;
static bool g_cache_req_mount = false;
static bool g_cache_req_queued = false;

static void queue_slot_cache_sync(const slotfs::Marker& m)
{
    g_cache_req_mount = m.coop;
    g_cache_req_host = m.coop ? m.host : "";
    g_cache_req_planet = m.coop ? m.planet : "";
    if (g_cache_req_queued)
        return;
    g_cache_req_queued = true;
    H->run_outside_frame(
        [](void*) {
            g_cache_req_queued = false;
            if (g_cache_req_mount)
                creations::mount_slot_cache(g_cache_req_host, g_cache_req_planet);
            else
                creations::unmount_slot_cache();
        },
        nullptr);
}

static void refresh_slot_watch_base()
{
    std::wstring db = current_db_dir(false);
    if (!db.empty() && db == g_sw.slot) {
        g_sw.base = std::max(g_sw.base, newest_planet_write(db));
    } else if (!g_sw.slot.empty()) {
        g_sw.base = std::max(g_sw.base, newest_planet_write(g_sw.slot));
    }
}

void slot_tick(bool guest)
{
    g_cheat_is_guest = guest;
    if (guest)
        g_cheat_is_host = false;
    const uint32_t cur_mode = game::mode_id();
    if (guest && cur_mode != 0 && cur_mode != modes::kMenu && cur_mode != modes::kLoad) {
        g_was_guest_in_slot = true;
    } else if (!guest && cur_mode == modes::kMenu && !g_handoff_own_pending) {
        g_was_guest_in_slot = false;
        g_handoff_own_loaded_slot.clear();
    }
    handoff_own_progress_tick();
    double now = H->time_seconds();
    // BUG-1793 (GAW-14): refresh g_sw.base immediately whenever guest role flips (and while any
    // save started as guest is still finishing) so a co-op save never triggers a false own-mark.
    if (guest != g_sw.was_guest) {
        if (g_sw.was_guest && !guest && save_busy())
            g_sw.grace_save = true;
        g_sw.was_guest = guest;
        refresh_slot_watch_base();
    }
    if (g_sw.grace_save) {
        refresh_slot_watch_base();
        if (!save_busy())
            g_sw.grace_save = false;
    }
    if (now < g_sw.next)
        return;
    g_sw.next = now + 1.0;
    std::wstring db = current_db_dir(false);
    if (db != g_sw.slot) {
        g_sw = SlotWatch{db, db.empty() ? slotfs::Marker{} : slotfs::marker(db), db.empty() ? 0 : newest_planet_write(db),
                         now + 1.0, 0, guest, false};
        g_was_guest_in_slot = guest && cur_mode != 0 && cur_mode != modes::kMenu && cur_mode != modes::kLoad;
        if (!same_slot_path(g_handoff_rivals_loaded_slot, db))
            g_handoff_rivals_loaded_slot.clear();
        if (!same_slot_path(g_handoff_own_loaded_slot, db))
            g_handoff_own_loaded_slot.clear();
        if (g_sw.m.coop) {
            g_sw.old_planets = share_logic::other_planets(planet_files(db), g_sw.m.planet);
            if (guest)
                creations::flush_slot_cache(g_sw.m.host, g_sw.m.planet);
            else
                queue_slot_cache_sync(g_sw.m);
        } else {
            queue_slot_cache_sync(slotfs::Marker{});
        }
        return;
    }
    if (guest && g_sw.m.coop && !g_sw.slot.empty() && now >= g_handoff_next_write) {
        g_handoff_next_write = now + 3.0;
        persist_guest_handoff_state(g_sw.slot, false);
    }
    if (!guest && g_sw.m.coop && !g_sw.slot.empty() && cur_mode != 0 && cur_mode != modes::kMenu &&
        cur_mode != modes::kLoad) {
        try_import_handoff_for_slot(g_sw.slot, g_sw.m.host, false);
    }
    if (!g_sw.m.coop || g_sw.m.own || !slotfs::g_own_fix)
        return;
    uint64_t t = newest_planet_write(db);
    if (guest || t <= g_sw.base) {
        g_sw.base = std::max(g_sw.base, t);
        return;
    }
    std::string planet = modes::current_world_name();
    if (planet.size() > 4 && planet.compare(planet.size() - 4, 4, ".spo") == 0)
        planet.resize(planet.size() - 4);
    if (!slotfs::mark_own(db, planet)) {
        g_sw.base = t; // (tried again at the next save)
        H->log(M, SK_WARN, "world: could not mark %s as your own save (BUG-1434)", narrow(db).c_str());
        return;
    }
    g_sw.m.own = true;
    g_own_marks++;
    H->log(M, SK_INFO, "world: a save of %s in %s, a copy of %s's world: the slot is your own now, later shares leave it "
                       "alone (BUG-1434)", planet.c_str(), narrow(db).c_str(), g_sw.m.host.c_str());
    g_feed(std::string(i18n::tr("your game in ")) + narrow(db.substr(db.find_last_of(L'\\') + 1)) +
           i18n::tr(" (a copy of ") + g_sw.m.host +
           i18n::tr("'s world) is saved as your own: a world ") + g_sw.m.host +
           i18n::tr(" sends later goes into another slot"));
}

bool copy_origin(std::string& slot, std::string& host, std::string& planet, bool& own)
{
    if (!g_sw.m.coop)
        return false;
    slot = narrow(g_sw.slot.substr(g_sw.slot.find_last_of(L'\\') + 1));
    host = g_sw.m.host;
    planet = g_sw.m.planet;
    own = g_sw.m.own;
    return true;
}

int copy_old_planets() { return g_sw.m.coop ? g_sw.old_planets : 0; }

// BUG-1434 (0.7.17): "continue the last co-op world". After a role swap the new host's galaxy menu showed its copy of
// the first host's galaxy and it started an old planet there. A host without a game (the galaxy menu) gets a Continue
// button in the co-op window for the co-op world it played last: the copy the save database points to when it is one
// and holds its planet, else the co-op copy (sporecoop.txt) whose planet file was written last. Off
// (`coop.fix world.continue_coop off`): no such button (0.7.16.1).
static bool g_continue_fix = true;
COOP_FIX("world.continue_coop", "BUG-1434", g_continue_fix, "world: a host in the galaxy menu can continue the co-op world it played last (its copy of that world) from the co-op window");
static unsigned g_continues; // tests: continue loads started

std::vector<CoopWorld> list_coop_worlds()
{
    std::vector<CoopWorld> out;
    if (!g_continue_fix)
        return out;
    std::wstring games = games_dir();
    if (games.empty())
        return out;
    std::wstring cur_db = current_db_dir(true);
    auto ieq = [](const std::string& a, const std::string& b) {
        if (a.size() != b.size())
            return false;
        for (size_t i = 0; i < a.size(); i++)
            if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
                return false;
        return true;
    };
    WIN32_FIND_DATAW fd{};
    HANDLE h = FindFirstFileW((games + L"\\Game*").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE)
        return out;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY))
            continue;
        std::wstring sname_w = fd.cFileName;
        // Accept only real Spore save slot directories ("Game<digits>"), ignoring backups like "Game1.old"
        if (sname_w.size() <= 4 || _wcsnicmp(sname_w.c_str(), L"Game", 4) != 0)
            continue;
        bool digits_only = true;
        for (size_t i = 4; i < sname_w.size(); i++)
            if (!iswdigit(sname_w[i])) {
                digits_only = false;
                break;
            }
        if (!digits_only)
            continue;
        bool is_game0 = (_wcsicmp(sname_w.c_str(), L"Game0") == 0);
        std::wstring dir = games + L"\\" + sname_w;
        slotfs::Marker m = slotfs::marker(dir);
        if (is_game0)
            continue; // Game0 is Spore's default galaxy menu slot (always shown on startup)
        std::string sname = narrow(sname_w);
        std::wstring dir_low = dir;
        for (auto& ch : dir_low)
            ch = towlower(ch);
        bool is_cur = !cur_db.empty() && dir_low == cur_db;
        WIN32_FIND_DATAW pf{};
        HANDLE ph = FindFirstFileW((dir + L"\\*.spo").c_str(), &pf);
        if (ph == INVALID_HANDLE_VALUE)
            continue;
        do {
            if (pf.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
                continue;
            std::string fn = narrow(pf.cFileName);
            if (!is_planet_file(fn))
                continue;
            std::string stem = fn.substr(0, fn.size() - 4);
            bool matches_marker = m.coop && !m.planet.empty() && ieq(stem, m.planet);
            uint64_t t = ((uint64_t)pf.ftLastWriteTime.dwHighDateTime << 32) | pf.ftLastWriteTime.dwLowDateTime;
            if (is_cur && matches_marker)
                t = UINT64_MAX; // keep active co-op slot's planet first (BUG-1434 compatibility)
            CoopWorld w;
            w.slot = sname;
            w.planet = stem;
            w.host = matches_marker ? m.host : "";
            w.own = !m.coop || m.own || !matches_marker;
            w.mtime = t;
            out.push_back(std::move(w));
        } while (FindNextFileW(ph, &pf));
        FindClose(ph);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    std::sort(out.begin(), out.end(), [](const CoopWorld& a, const CoopWorld& b) {
        if (a.mtime != b.mtime)
            return a.mtime > b.mtime;
        if (a.slot != b.slot)
            return a.slot < b.slot;
        return a.planet < b.planet;
    });
    return out;
}

bool last_coop_world(std::string& slot_name, std::string& host, std::string& planet)
{
    auto list = list_coop_worlds();
    if (list.empty())
        return false;
    slot_name = list[0].slot;
    host = list[0].host;
    planet = list[0].planet;
    return true;
}

bool continue_coop_pick(const std::string& slot_name, const std::string& planet, std::string& said)
{
    if (!g_continue_fix) {
        said = "continue is off (world.continue_coop)";
        return false;
    }
    if (game::mode_id() != modes::kMenu) {
        said = "continue works from the galaxy menu";
        return false;
    }
    std::string err;
    if (!load_local(slot_name, planet, err)) {
        said = err;
        return false;
    }
    std::wstring slot_dir = games_dir() + L"\\" + widen(slot_name);
    slotfs::Marker m = slotfs::marker(slot_dir);
    g_continues++;
    if (m.coop) {
        // GD-67 (BUG-1817): restore Guest's persisted Rivals and Own-Progress handoff snapshots when continuing.
        g_was_guest_in_slot = false;
        g_mode_warned_slot.clear();
        g_handoff_rivals_loaded_slot.clear();
        g_handoff_own_loaded_slot.clear();
        try_import_handoff_for_slot(slot_dir, m.host, true);
    }
    H->log(M, SK_INFO, "world: continuing the co-op world %s (%s) from %s (BUG-1434)", planet.c_str(),
           m.coop ? (m.host + "'s world").c_str() : "local slot", slot_name.c_str());
    said = "continuing " + planet + " from " + slot_name + (m.coop ? " (" + m.host + "'s world)" : "");
    return true;
}

bool continue_coop(std::string& said)
{
    std::string slot, host, planet;
    if (!last_coop_world(slot, host, planet)) {
        said = g_continue_fix ? "no co-op world to continue" : "continue is off (world.continue_coop)";
        return false;
    }
    return continue_coop_pick(slot, planet, said);
}

bool on_non_default_slot(std::string& slot_name)
{
    slot_name.clear();
    std::wstring db = current_db_dir(false);
    if (db.empty())
        return false;
    size_t sep = db.find_last_of(L'\\');
    std::wstring leaf = sep == std::wstring::npos ? db : db.substr(sep + 1);
    if (_wcsicmp(leaf.c_str(), L"Game0") == 0)
        return false;
    std::wstring g0 = games_dir() + L"\\Game0";
    if (GetFileAttributesW(g0.c_str()) == INVALID_FILE_ATTRIBUTES)
        return false;
    slot_name = narrow(leaf);
    return true;
}

static std::string g_switch_slot_req;
bool switch_menu_slot(const std::string& slot_name, std::string& said)
{
    if (game::mode_id() != modes::kMenu) {
        said = "switching galaxy works from the galaxy menu";
        return false;
    }
    std::wstring slot_dir = games_dir() + L"\\" + widen(slot_name);
    if (GetFileAttributesW(slot_dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
        said = "save slot " + slot_name + " not found";
        return false;
    }
    g_switch_slot_req = slot_name;
    H->run_outside_frame(
        [](void*) {
            std::string target = g_switch_slot_req;
            if (target.empty() || game::mode_id() != modes::kMenu)
                return;
            void* db = skg::cdecl_call<void*>(H->sym("Resource::GetDatabaseByID"), 0x4729A47u);
            uintptr_t starget = H->sym("Simulator::cStarManager::Get"),
                      readstars = H->sym("Simulator::cStarManager::ReadStarsFromSaveDB");
            if (!db || !starget || !readstars)
                return;
            std::wstring slot_dir = games_dir() + L"\\" + widen(target);
            slotfs::Marker sm = slotfs::marker(slot_dir);
            if (sm.coop)
                creations::mount_slot_cache(sm.host, sm.planet);
            else
                creations::unmount_slot_cache();
            std::u16string dir;
            for (wchar_t c : slot_dir + L"\\")
                dir += (char16_t)(c == L'\\' ? L'/' : c);
            skg::vcall<bool>(db, 0x1C / 4); // Close
            bool set = skg::vcall<bool>(db, 0x2C / 4, dir.c_str()); // SetLocation
            bool open = set && skg::vcall<bool>(db, 0x18 / 4, 3, 6, 0); // Open
            if (open)
                if (void* smgr = skg::cdecl_call<void*>(starget))
                    skg::thiscall<void>(readstars, smgr);
            H->log(M, SK_INFO, "world: switched galaxy menu to %s (SetLocation %d, Open %d)", target.c_str(), set, open);
        },
        nullptr);
    said = "switched galaxy to " + slot_name;
    return true;
}

void guest_tick()
{
    intro_in_stage_tick();
    via_menu_tick();
    menu_intro_tick();
    menu_splash_tick();
    menu_movie_tick();
    menu_intro_return_tick();
    deferred_tick();
    box_tick();
    resave_tick(); // BUG-1413
    // BUG-0869: step the guest's Cell warm reconnect receipt (PendingLoad -> Active, or clear when leaving Cell).
    if (g_guest_resume.phase() != world_resume::GuestState::Phase::Empty) {
        double now_s = H->time_seconds();
        std::string gkey;
        if (g_guest_resume.phase() == world_resume::GuestState::Phase::PendingLoad ||
            now_s - g_guest_key_check_at >= 1.0) {
            g_guest_key_check_at = now_s;
            gkey = current_game_key();
        }
        const char* cleared_why = nullptr;
        if (g_guest_resume.tick(game::mode_id(), game::stage_epoch(modes::kCell), modes::current_world(),
                                gkey, load_queued(), GetTickCount64(), &cleared_why)) {
            H->log(M, SK_INFO, "world: Cell warm reconnect receipt %016llX armed (world %08X, epoch %u, BUG-0869)",
                   (unsigned long long)g_guest_resume.active_receipt(), g_guest_resume.world_id(),
                   g_guest_resume.stage_epoch());
        } else if (cleared_why) {
            H->log(M, SK_INFO, "world: cleared Cell warm reconnect receipt (%s, BUG-0869)", cleared_why);
        }
    }
}

#endif // !WORLD_PENDING_TEST_ONLY && !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_DRAIN_TEST_ONLY)
static void pending_shares_tick()
{
    for (size_t i = 0; i < g_pending.size();) {
        auto& p = g_pending[i];
        uint64_t now = GetTickCount64();
        if (p.need_save && g_one_save_fix) {
            // BUG-0112: a save for another share is posted already and not written yet (2+ guests
            // waiting at a stage change, or a guest that joins during another one's save): this
            // share goes out with it. N saves in one frame (or a second one during the first) may
            // break the slot and left a "game saved" box open on the host.
            // BUG-1294 (found by the Lineages fork, its BUG-9166): only with a save posted when or after this share was
            // asked for; an older one in flight lacks the change the share is for: this share waits and saves itself
            bool wait = false;
            for (auto& q : g_pending) {
                if (&q == &p)
                    continue;
                auto m = share_wait::merge(g_share_fresh_fix, p.asked, !q.need_save && q.latest && now < q.latest, q.posted);
                if (m == share_wait::Merge::Wait) {
                    wait = true;
                    continue;
                }
                if (m == share_wait::Merge::Join) {
                    p.need_save = false;
                    p.at = q.at;
                    p.latest = q.latest;
                    p.mode = q.mode;
                    p.posted = q.posted;
                    H->log(M, SK_INFO, "world: the share for player %u goes out with the save for player %u",
                           p.peer, q.peer);
                    wait = false;
                    break;
                }
            }
            if (wait && p.need_save) {
                // BUG-1294 (lab run 20261119-104136): its own save posted in the frame the other share went out (80 ms
                // after that save's box was confirmed) was dropped by the game (no box, nothing written, try 2 after
                // 10 s); it is posted kFreshGapMs after the other share left
                p.next_try = std::max(p.next_try, now + kFreshGapMs);
                if (!p.wait_said) {
                    p.wait_said = true;
                    g_fresh_waits++;
                    H->log(M, SK_INFO, "world: the share for player %u waits for its own save (the save being written was "
                           "posted before it was asked for, BUG-1294)", p.peer);
                }
                i++;
                continue;
            }
        }
        if (p.need_save && g_respawn_fix && now < p.asked + 120000 && host_dead_now()) { // BUG-1295
            if (!p.dead_said) {
                p.dead_said = true;
                g_dead_waits++;
                H->log(M, SK_INFO, "world: the share for player %u waits until the host's creature lives again (BUG-1295)",
                       p.peer);
            }
            if (g_feed && now >= g_dead_told + 30000) {
                g_dead_told = now;
                g_feed(i18n::tr("a player is joining: respawn so they can enter your world"));
            }
            i++;
            continue;
        }
        if (p.need_save) { // BUG-1577: never start a share save while Pause Menu / modal dialog / Sporepedia is up
            if (const char* pwhy = share_pause_block_reason()) {
                if (!p.pause_said) {
                    p.pause_said = true;
                    g_pause_share_waits++;
                    H->log(M, SK_INFO, "world: the share save for player %u waits while %s (BUG-1577)", p.peer, pwhy);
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
            double since = g_share_settled_since;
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
                    p.posted = now; // BUG-1294
                    p.mode = game::mode_id();
                    if (g_land_after_ms >= 0 && p.mode == modes::kSpace) { // tests: the ship lands before the save is written
                        g_land_at = now + (uint64_t)g_land_after_ms;
                        g_land_after_ms = -1;
                    }
                } else {
                    p.next_try = now + g_share_retry_ms;
                    p.on_planet = why.rfind("leave the planet", 0) == 0;
                    // BUG-1607: do not alarm players with "a player is waiting for the world: finish or quit the
                    // adventure..." while hosting a Galactic Adventure (adventure.cpp posts the Quick Play join hint).
                    if (!p.told && !(g_adventure_fix && game::mode_id() == modes::kScenario))
                        g_feed(std::string(i18n::tr("a player is waiting for the world: ")) +
                               i18n::tr(why.c_str()));
                    p.told = true;
                }
            }
            i++;
            continue;
        }
        // the save is complete when its box shows up (box_tick confirms it) or a silent save finished writing
        const bool silent_done = g_saved_at != 0 && g_silent_save_done_at >= g_saved_at;
        const bool confirmed = ::world::save_confirmed(g_saved_at, g_box_seen_at, g_silent_save_done_at);
        if (!silent_done && (now < p.at || (p.latest && now < p.latest && !confirmed))) {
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
        if (p.mode == modes::kSpace && g_saved_at && g_planet_write_at >= g_saved_at) {
            H->log(M, SK_WARN, "world: the save for player %u was written on a planet (%llu ms after it was posted, the ship had landed): "
                   "saving again off the planet", p.peer, (unsigned long long)(g_planet_write_at - g_saved_at));
            g_planet_saves++; // (g_planet_write_at stays: a share that went out with the same save sees it too)
            p.need_save = true;
            p.next_try = now + 1000;
            p.latest = 0;
            i++;
            continue;
        }
        std::string err;
        bool stale_failed = false;
        if (p.latest && !confirmed && g_share_settle_fix) {
            // BUG-0276 / BUG-2169: no box / no silent confirmation: require proof that the save actually updated the
            // slot on every attempt, including the final retry. Separate freshness verification from retries.
            std::string planet;
            bool slot_missing = false;
            std::wstring slot = current_slot(planet, slot_missing);
            uint64_t posted = ((uint64_t)g_saved_ft.dwHighDateTime << 32) | g_saved_ft.dwLowDateTime;
            uint64_t wrote = slot.empty() ? 0 : newest_write(slot);
            bool stale = !wrote || (posted && wrote + 20000000ull < posted); // 2 s of slack for coarse file times
            if (g_saved_base && wrote <= g_saved_base)
                stale = true; // nothing newer than before the save (the slack let those files pass)
            if (stale) {
                g_stale_saves++;
                if (p.saves < 3) {
                    H->log(M, SK_WARN, "world: no saved box and no file written %llu ms after the save for player %u: saving again (try %d)",
                           (unsigned long long)(now - g_saved_at), p.peer, p.saves + 2);
                    p.saves++;
                    p.need_save = true;
                    p.next_try = now + 1000;
                    p.latest = 0;
                    i++;
                    continue;
                }
                H->log(M, SK_WARN, "world: no saved box and no file written %llu ms after final save try %d for player %u: refusing stale share (BUG-2169)",
                       (unsigned long long)(now - g_saved_at), p.saves + 1, p.peer);
                g_planet_missing = false;
                err = "the save did not complete (no newer save file after retries)";
                stale_failed = true;
            }
        }
        if (!stale_failed) {
            if (p.latest && !confirmed)
                H->log(M, SK_INFO, "world: no saved box %llu ms after the save: sharing anyway (fresh write confirmed)",
                       (unsigned long long)(now - g_saved_at));
            else if (p.latest && g_saved_at) { // support log: the save's length (its box came up or silent save wrote)
                const uint64_t done_at = silent_done ? g_silent_save_done_at : g_box_seen_at;
                H->log(M, SK_INFO, "world: the save for player %u was written in %llu ms (try %d)", p.peer,
                       (unsigned long long)(done_at >= g_saved_at ? done_at - g_saved_at : 0), p.saves + 1);
            }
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
        }
        if (!err.empty())
            g_feed(std::string(i18n::tr("cannot share the world: ")) +
                   i18n::tr(err.c_str()));
        uint8_t fpeer = p.peer;
        uint32_t ftag = p.tag;
        bool failed = !err.empty(), missing = g_planet_missing;
        g_pending.erase(g_pending.begin() + i); // p is invalid from here
        if (failed) {
            g_peer_last_share.erase(fpeer); // CORE-02: never suppress retries after a failed share
            if (g_share_failed)
                g_share_failed(fpeer, ftag, missing); // BUG-0231: coop.cpp retries
        } else {
            uint32_t m = game::mode_id(), w = modes::current_world();
            if (ftag != 0 && is_stage_mode(m) && w != 0)
                g_peer_last_share[fpeer] = {ftag, m, w};
        }
        if (g_reload_due && !failed)
            g_reload_shared = true; // BUG-1505
        if (g_reload_due && !failed && g_pending.empty()) // BUG-0332: the save has gone out to every guest
            host_reload_now();
    }
    // BUG-1505: the last pending share failed or its guest left (the loops above) after another one went out
    if (g_reload_any_fix && g_reload_due && g_reload_shared && g_pending.empty()) {
        H->log(M, SK_INFO, "world: the last pending share ended without going out; the reload is due for the guests that "
               "got the save (BUG-1505)");
        host_reload_now();
    }
}
#endif // !WORLD_DRAIN_TEST_ONLY
#if !defined(WORLD_PENDING_TEST_ONLY) && !defined(WORLD_DRAIN_TEST_ONLY)

void tick(net::Session& s)
{
    g_cheat_is_host = s.connected() && s.role() == net::Role::Host;
    g_cheat_is_guest = s.connected() && s.role() == net::Role::Client;
    update_rivals_editor_tracker();
    const uint32_t cur_mode = game::mode_id();
    if (!g_cheat_is_guest && g_sw.m.coop && !g_sw.slot.empty() && !g_sw.m.host.empty() &&
        cur_mode != 0 && cur_mode != modes::kMenu && cur_mode != modes::kLoad &&
        g_sw.m.host != s.name_of(0)) {
        try_import_handoff_for_slot(g_sw.slot, g_sw.m.host, false);
    }
    handoff_own_progress_tick();
    intro_in_stage_tick();
    via_menu_tick();
    menu_intro_tick();
    menu_splash_tick();
    menu_movie_tick();
    menu_intro_return_tick();
    deferred_tick();
    box_tick();
    resave_tick(); // BUG-1413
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
                release_out(o);
        for (size_t i = 0; i < g_drain.size();)
            if (!here(g_drain[i].peer))
                g_drain.erase(g_drain.begin() + i);
            else
                i++;
        for (auto it = g_peer_last_share.begin(); it != g_peer_last_share.end();) {
            if (!here(it->first))
                it = g_peer_last_share.erase(it);
            else
                ++it;
        }
    }
    if (g_land_at && GetTickCount64() >= g_land_at) {
        g_land_at = 0;
        H->log(M, SK_INFO, "world: test: landing after the share save: %s", spacecoop::debug({"land"}).c_str());
    }
    pending_shares_tick();
    for (auto& o : g_out) {
        if (o.done)
            continue;
        if (!o.header_sent) {
            if (!net::send_world_offer(s, o.peer, o.world_id, o.planet, o.files,
                                       i18n::tr("This world is too large for the guest's version. Update SporeCoop on the guest's computer."),
                                       o.done_message().size())) {
                release_out(o); // missing peer or incompatible transfer
                continue;
            }
            g_world_offers_sent++;
            o.header_sent = true;
            o.msgs_queued = 1;
            o.rate_t = GetTickCount64();
            o.rate_acked = 0;
            o.chunks_per_sec = 0.0;
            o.rate_sampled = false;
            s.link_of(o.peer, o.l0);
        }
        // BUG-1704: let paced world_species_out bundles drain ahead of world chunks & MSG_WORLD_DONE
        // so guest species are registered before load without bursting >10,000 chunks into rel_out_.
        if (g_species_busy && g_species_busy(o.peer))
            continue;
        // flow control: keep a bounded number of reliable messages in flight.
        // LAN / local peers (short round trip) get 600; slower WAN or unknown-RTT links adapt
        // within 24..160 based on observed ack throughput and RTT so bulk chunks never queue > 1 s
        // ahead of reliable gameplay messages (BUG-1877).
        int rtt = s.rtt_of(o.peer);
        size_t pend = s.pending_to(o.peer);
        uint64_t now_ms = GetTickCount64();
        if (now_ms > o.rate_t && now_ms - o.rate_t >= 500) {
            size_t acked_now = o.msgs_queued > pend ? (o.msgs_queued - pend) : 0;
            double dt = (double)(now_ms - o.rate_t) / 1000.0;
            double inst = (acked_now > o.rate_acked && dt > 0.0) ? (double)(acked_now - o.rate_acked) / dt : 0.0;
            if (std::isfinite(inst) && inst >= 0.0)
                o.chunks_per_sec = o.rate_sampled ? (o.chunks_per_sec * 0.6 + inst * 0.4) : inst;
            o.rate_t = now_ms;
            o.rate_acked = acked_now;
            o.rate_sampled = true;
        }
        size_t window = 600;
        if (rtt < 0 || rtt >= 40) {
            constexpr size_t kWanMin = 24, kWanMax = 160;
            if (!o.rate_sampled) {
                size_t init_w = rtt >= 40 ? (size_t)(4800 / rtt) : (size_t)48;
                window = std::clamp<size_t>(init_w, kWanMin, 64);
            } else {
                double target = (std::isfinite(o.chunks_per_sec) && o.chunks_per_sec > 0.0) ? (o.chunks_per_sec * 0.8) : 0.0;
                size_t rate_w = target > (double)kWanMax ? kWanMax : (size_t)target;
                size_t rtt_cap = rtt >= 40 ? std::clamp<size_t>((size_t)(24000 / rtt), kWanMin, kWanMax) : kWanMax;
                window = std::clamp<size_t>(std::min(rate_w, rtt_cap), kWanMin, kWanMax);
            }
        }
        int budget = 300;
        while (budget-- > 0 && s.pending_to(o.peer) < window && !o.done) {
            if (o.fi >= o.files.size()) {
                bool queued_done = s.send_reliable_to(o.peer, net::MSG_WORLD_DONE, o.done_message());
                uint64_t ms = GetTickCount64() - o.t0;
                size_t bytes = 0;
                for (auto& f : o.files)
                    bytes += f.data.size();
                release_out(o);
                H->log(M, SK_INFO, "world: transfer to %u queued completely (%u KB in %.1f s, %.0f KB/s, rtt %d ms)", o.peer,
                       (unsigned)(bytes >> 10), ms / 1000.0, ms ? (bytes / 1024.0) / (ms / 1000.0) : 0.0, s.rtt_of(o.peer));
                if (queued_done)
                    begin_drain(s, o.peer, o.t0, bytes >> 10, o.l0);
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
                o.msgs_queued++;
            }
            net::WorldChunk ch;
            ch.index = (uint16_t)o.fi;
            ch.offset = (uint32_t)o.off;
            size_t n = std::min<size_t>(net::kWorldChunkBytes, f.data.size() - o.off);
            ch.data.assign(f.data.begin() + o.off, f.data.begin() + o.off + n);
            net::Writer w;
            ch.write(w);
            s.send_reliable_to(o.peer, net::MSG_WORLD_CHUNK, w);
            o.msgs_queued++;
            o.off += n;
            if (o.off >= f.data.size()) {
                o.fi++;
                o.off = 0;
            }
        }
    }
    // BUG-1744: erase finished/cancelled transfers anywhere in g_out so a slow front peer never pins dead buffers
    g_out.erase(std::remove_if(g_out.begin(), g_out.end(), [](const Out& o) { return o.done; }), g_out.end());
    drain_tick(s);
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

std::string current_game_key()
{
    std::string planet = modes::current_world_name();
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
// (in space: the planet first); the save is loaded once the menu is up (~1 s + g_menu_settle). A
// request that comes while the game is in the menu waits for the settle too and also loads outside
// the frame: a world received in the menu right after it opened was loaded at once from inside
// Present and the menu's planet faulted (docs/re/space.md 8.3).
bool load_slot(const std::wstring& slot, const std::string& planet_file, std::string& err, const std::string& share_host)
{
    if (!H) {
        err = "load symbols missing";
        return false;
    }
    g_load_started_at = H->time_seconds(); // BUG-1687 (#7): arm keepalive grace before blocking load
    if (!H->sym("Resource::GetDatabaseByID") || !H->sym("Simulator::cGamePersistenceManager::LoadGameByName")) {
        err = "load symbols missing";
        return false;
    }
    // queued: via_menu_tick (every frame) leaves a running stage for the galaxy menu, waits there
    // until the menu has settled and loads outside the frame; the newest request wins
    double since = g_via_menu.on ? g_via_menu.since : H->time_seconds();
    double posted = g_via_menu.on ? g_via_menu.posted : 0;
    if (g_load_dispatch_fix) {
        g_dispatched_load.supersede();
        g_deferred = Deferred{};
    }
    g_via_menu = ViaMenu{true, slot, planet_file, since, posted, !share_host.empty(), share_host};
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
    slotfs::Marker sm = slotfs::marker(slot);
    if (sm.coop)
        creations::mount_slot_cache(sm.host, sm.planet);
    else
        creations::unmount_slot_cache();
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
    if (game::mode_id() == modes::kMenu) {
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
    g_sw.next = 0; // force immediate slot_tick refresh on next frame so g_sw.slot tracks the newly opened slot
    skg::thiscall<void>(loadby, mgr, name.c_str());
    H->log(M, SK_INFO, "world: loading %s from %s", planet_file.c_str(), narrow(slot).c_str());
    return true;
}

static void finish(const std::string& host_name, const std::string& host_addr, uint64_t resume_receipt)
{
    uint32_t crc = 0;
    for (auto& [i, f] : g_in.files) {
        crc = net::crc32_update(crc, (const uint8_t*)f.rel.data(), f.rel.size());
        crc = net::crc32_update(crc, f.data.data(), f.data.size());
    }
    if (crc != g_in.offer.world_id) {
        g_feed(i18n::tr("world transfer failed: checksum mismatch"));
        g_in = In{};
        return;
    }
    // BUG-0847: every file of the offer, in full (the checksum covers only what arrived)
    if (slotfs::g_collect_fix && !g_in.complete()) {
        H->log(M, SK_WARN, "world: the world from %s is incomplete: %u of %u files, %u of %u bytes", host_name.c_str(),
               (unsigned)g_in.files.size(), (unsigned)g_in.offer.file_count, g_in.received, g_in.offer.total_size);
        g_feed(i18n::tr("world transfer failed: the world is incomplete"));
        g_in = In{};
        return;
    }
    std::vector<std::string> rels;
    for (auto& [i, f] : g_in.files) {
        if (!safe_rel(f.rel)) { // checked on arrival already; never write outside the slot
            g_in = In{};
            return;
        }
        rels.push_back(f.rel);
    }
    std::string planet = planet_file(rels, g_in.offer.planet);
    std::string note;
    std::wstring slot = slotfs::pick(games_dir(), current_db_dir(), host_name, g_in.offer.planet, planet, !g_auto_load, note);
    if (slot.empty()) {
        g_feed(i18n::tr("world transfer failed: no free save slot"));
        g_in = In{};
        return;
    }
    if (!note.empty())
        g_feed(note);
    auto is_ignored_sidecar = [](const std::string& rel) {
        size_t sl = rel.find_last_of("/\\");
        std::string name = sl == std::string::npos ? rel : rel.substr(sl + 1);
        for (auto& ch : name)
            ch = (char)tolower((unsigned char)ch);
        if (name.size() >= 13 && name.compare(0, 9, "sporecoop") == 0 && name.compare(name.size() - 4, 4, ".txt") == 0)
            return true;
        if (name.size() >= 4 && name.compare(name.size() - 4, 4, ".tmp") == 0)
            return true;
        return false;
    };
    std::vector<const File*> files;
    for (auto& [i, f] : g_in.files) {
        if (is_ignored_sidecar(f.rel))
            continue;
        files.push_back(&f);
    }
    std::string werr;
    bool moved = false;
    bool wrote = slotfs::write_or_fallback(games_dir(), slot, current_db_dir(), files, host_name, g_in.offer.planet,
                                           planet, crc, werr, moved);
    if (!slotfs::g_kept_backup.empty()) { // BUG-1434: (a guard: pick does not choose such a slot)
        H->log(M, SK_WARN, "world: the old copy in %s held your own progress: it was moved to %s", narrow(slot).c_str(),
               narrow(slotfs::g_kept_backup).c_str());
        g_feed(std::string(i18n::tr("your own progress in the old copy of ")) +
               host_name + i18n::tr("'s world was kept in ") + narrow(slotfs::g_kept_backup));
    }
    if (moved) {
        H->log(M, SK_WARN, "world: the old copy was in use: the world went into %s", narrow(slot).c_str());
        g_feed(std::string(i18n::tr("the old copy of ")) + host_name +
               i18n::tr("'s world was in use: the world went into another save slot"));
    }
    if (!wrote) {
        // not marked, not loaded: a half-written world hung or faulted in LoadGame
        H->log(M, SK_WARN, "world: could not write the world into %s: %s", narrow(slot).c_str(), werr.c_str());
        g_feed(std::string(i18n::tr("could not save the world of ")) + host_name + ": " +
               werr);
        g_in = In{};
        return;
    }
    const bool is_rivals = rivals::enabled() &&
                           (rivals::config().any_rivals() || rivals::active_in_stage() || rivals::lobby_any_rivals());
    const bool is_own_prog = own_progress::active() || settings::get(settings::kSharedDna) == 2;
    if (!is_rivals)
        DeleteFileW((slot + L"\\sporecoop_rivals.txt").c_str());
    if (!is_own_prog)
        DeleteFileW((slot + L"\\sporecoop_own_progress.txt").c_str());
    append_coop_mode_marker(slot);
    persist_guest_handoff_state(slot, true);
    creations::flush_slot_cache(host_name, g_in.offer.planet);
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
        err = g_in.offer.planet.empty()
                  ? std::string(i18n::tr("the host has not saved its game yet"))
                  : std::string(i18n::tr("the planet ")) + g_in.offer.planet +
                        i18n::tr(" is not in it");
    H->log(M, SK_INFO, "world: the host plays %s: loading %s", g_in.offer.planet.c_str(),
           planet.empty() ? "nothing" : planet.c_str());
    g_in = In{};
    // BUG-0452: a creature of the host's world has parts this game does not have (another parts pack or
    // a mod): loading the world faulted at 0x41F3B in the game's model bake. Not loaded; the player
    // is told why
    if (std::string need = creations::world_missing_parts(); !need.empty() && !planet.empty()) {
        H->log(M, SK_WARN, "world: not loading %s: the host's creature(s) %s use parts this game does "
               "not have (BUG-0452)", planet.c_str(), need.c_str());
        g_feed(std::string(i18n::tr("cannot load ")) + host_name +
               i18n::tr("'s world: their creature ") + need +
               i18n::tr(" uses parts this game does not have. Install the pack or mod they come from, or the host replaces those parts"));
        return;
    }
    auto arm_receipt = [&] {
        if (!g_warm_reconnect_fix || resume_receipt == 0 || planet.empty())
            return;
        std::string skey = canonical_slot_key(slot, planet);
        uint32_t pwid = net::crc32_update(0, (const uint8_t*)planet.data(), planet.size());
        std::string haddr = !host_addr.empty() ? host_addr : g_join_resolved_addr;
        g_guest_resume.arm_pending(resume_receipt, haddr, g_join_raw_addr, skey, pwid,
                                   game::stage_epoch(modes::kCell), GetTickCount64());
        H->log(M, SK_INFO, "world: received Cell warm reconnect receipt %016llX (pending load of %s, world %08X, BUG-0869)",
               (unsigned long long)resume_receipt, planet.c_str(), pwid);
    };
    // a player in its own editor (everybody evolves its own creature) loads it when it is back:
    // loading a world under an open editor crashed the game
    uint32_t mode = game::mode_id();
    if (g_auto_load && !planet.empty() && defer_campaign_load(mode)) {
        if (g_load_dispatch_fix) {
            g_dispatched_load.supersede();
            g_via_menu = ViaMenu{};
        }
        g_deferred = Deferred{true, slot, planet, host_name, 0};
        arm_receipt();
        g_feed(std::string(i18n::tr("the world of ")) + host_name +
               (mode == modes::kScenario && modes::adventure_sub_mode() != 1
                    ? i18n::tr(" will load when you leave the adventure")
                    : i18n::tr(" is loaded when you leave the editor")));
        return;
    }
    if (g_auto_load && !planet.empty() && load_slot(slot, planet, err, host_name)) {
        arm_receipt();
        g_feed(std::string(i18n::tr("loading the world of ")) + host_name + "...");
        return;
    }
    g_feed(std::string(i18n::tr("world of ")) + host_name + i18n::tr(" saved as ") + slot_name +
           i18n::tr(": load it from the main menu") +
           (err.empty() ? "" : " (" + err + ")"));
}

void on_message(uint8_t type, net::Reader& r, const std::string& host_name, const std::string& host_addr)
{
    switch (type) {
    case net::MSG_WORLD_OFFER: {
        if (g_in.begin(r, GetTickCount64())) {
            if (net::g_fix.name_clean) // BUG-0774: the planet name goes into logs and the slot marker
                g_in.offer.planet = utf8::clean_text(g_in.offer.planet, 120);
            g_world_offers_recv++;
            g_guest_resume.clear(); // BUG-0869: a new full world transfer supersedes any older receipt
            g_feed(std::string(i18n::tr("receiving world from ")) + host_name + " (" +
                   std::to_string(g_in.offer.total_size / 1024) + i18n::tr(" KB)"));
        }
        break;
    }
    case net::MSG_WORLD_FILE: {
        net::WorldFile wf;
        if (g_in.active) {
            try {
                if (!wf.read(r) || !g_in.add_file(wf, g_device_names_fix)) {
                    H->log(M, SK_WARN, "world: rejected file %u '%s' (%u bytes) from %s", wf.index,
                           utf8::clean_text(wf.path, 200).c_str(), wf.size, host_name.c_str());
                    g_feed(std::string(i18n::tr("the world from ")) + host_name +
                           i18n::tr(" was rejected (bad file name or size)"));
                    g_in = In{};
                }
            } catch (const std::bad_alloc&) {
                H->log(M, SK_WARN, "world: out of memory allocating file %u (%u bytes)", wf.index, wf.size);
                g_in = In{};
            }
        }
        break;
    }
    case net::MSG_WORLD_CHUNK: {
        net::WorldChunk ch;
        if (g_in.active) {
            try {
                if (!ch.read(r) || !g_in.append(ch)) {
                    H->log(M, SK_WARN, "world: invalid chunk for file %u at %u", ch.index, ch.offset);
                    g_in = In{};
                    g_feed(i18n::tr("world transfer failed: the world is incomplete"));
                }
            } catch (const std::bad_alloc&) {
                H->log(M, SK_WARN, "world: out of memory growing file %u to %zu bytes", ch.index,
                       (size_t)ch.offset + ch.data.size());
                g_in = In{};
            }
        }
        break;
    }
    case net::MSG_WORLD_DONE: {
        world_resume::WorldDone done;
        if (!g_in.read_done(r, done)) {
            if (g_in.active) {
                g_in = In{};
                g_feed(i18n::tr("world transfer failed: the world is incomplete"));
            }
            break;
        }
        if (g_in.active) {
            finish(host_name, host_addr, done.has_receipt ? done.resume_receipt : 0);
        } else if (g_warm_reconnect_fix && done.resumed() && done.has_receipt && done.resume_receipt != 0 &&
                   g_guest_resume.accept_ack(done.resume_receipt)) {
            g_warm_resumes++;
            H->log(M, SK_INFO,
                   "world: warm reconnect accepted by %s (receipt %016llX, world %08X, BUG-0869): keeping current Cell tide pool",
                   host_name.c_str(), (unsigned long long)done.resume_receipt, done.world_id);
            g_feed(std::string(i18n::tr("reconnected to ")) + host_name +
                   i18n::tr("'s Cell world (no reload)"));
            cellsync::on_warm_resume_guest();
        }
        break;
    }
    }
}

bool progress(uint32_t& got, uint32_t& total)
{
    got = g_in.received;
    total = g_in.offer.total_size;
    return g_in.active;
}

std::string status()
{
    std::string s;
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
             g_via_menu.on ? ", load queued" : "",
             !g_deferred.on ? "" : game::mode_id() == modes::kScenario && modes::adventure_sub_mode() != 1
                                    ? ", load after the adventure" : ", load after the editor");
    s += b;
    snprintf(b, sizeof b, "share saves held while the stage settled %u, shares saved again (nothing written) %u\n",
             g_settle_waits, g_stale_saves); // tests (BUG-0276)
    s += b;
    snprintf(b, sizeof b, "shares saved again (written on a planet) %u\n", g_planet_saves); // tests (BUG-0357)
    s += b;
    snprintf(b, sizeof b, "shares that waited for their own save %u (fresh_save=%d)\n", g_fresh_waits,
             (int)g_share_fresh_fix); // tests (BUG-1294)
    s += b;
    snprintf(b, sizeof b, "shares that waited for the host's respawn %u (join_after_respawn=%d, host dead %d)\n", g_dead_waits,
             (int)g_respawn_fix, (int)host_dead_now()); // tests (BUG-1295)
    s += b;
    snprintf(b, sizeof b, "shares that waited for pause menu/dialog %u (share_not_paused=%d)\n", g_pause_share_waits,
             (int)g_share_not_paused_fix); // tests (BUG-1577)
    s += b;
    snprintf(b, sizeof b, "saved box: questions left alone %u, Enters for an OK outside the window %u\n", g_box_questions,
             g_box_enters); // tests (BUG-0846, BUG-0806)
    s += b;
    snprintf(b, sizeof b, "silent save: fix=%d ok=%u fail=%u\n", (int)g_silent_save_fix, g_silent_saves_ok,
             g_silent_saves_fail); // BUG-2259
    s += b;
    snprintf(b, sizeof b, "shares refused (a save file unreadable) %u, staged moves tried again %u\n", g_collect_failures,
             slotfs::g_move_retries); // tests (BUG-0847, BUG-0848)
    s += b;
    snprintf(b, sizeof b, "stale menu player cleared %u, editor quits refused %u\n", g_menu_player_cleared,
             g_editor_quits_refused); // tests (BUG-0284, BUG-1877)
    s += b;
    snprintf(b, sizeof b, "shares of the played planet alone %u, other planets left out %u (share_planet=%d)\n", g_planet_shares,
             g_planets_left_out, (int)g_share_planet_fix); // tests (BUG-1434)
    s += b;
    snprintf(b, sizeof b, "loads delayed for graphics device %u (active_device=%d, device_lost=%d, test_busy=%d)\n",
             g_device_load_waits, (int)g_active_device_fix, (int)g_device_lost, (int)g_test_device_busy); // tests (BUG-1537)
    s += b;
    snprintf(b, sizeof b,
             "warm_reconnect: enabled=%d warm_resumes=%u warm_fallbacks=%u world_offers_sent=%u world_offers_recv=%u host_receipts=%u guest_receipt=%016llX (%s)\n",
             (int)g_warm_reconnect_fix, g_warm_resumes, g_warm_fallbacks, g_world_offers_sent, g_world_offers_recv,
             (unsigned)g_host_ledger.size(), (unsigned long long)g_guest_resume.active_receipt(),
             g_guest_resume.state_name()); // tests (BUG-0869)
    s += b;
    snprintf(b, sizeof b, "rivals_editor_no_reload: fix=%d editor_share_skipped=%u\n",
             (int)g_editor_no_reload_fix, g_editor_share_skipped); // tests (BUG-1566)
    s += b;
    snprintf(b, sizeof b, "space_editor_no_reload: fix=%d space_editor_skipped=%u\n",
             (int)g_space_editor_no_reload_fix, g_space_editor_skipped); // tests (BUG-1578)
    s += b;
    if (g_sw.m.coop) // BUG-1434: the slot the save database points to is a co-op copy
        s += "slot " + narrow(g_sw.slot) + ": a copy of " + g_sw.m.host + "'s world, made for " + g_sw.m.planet +
             (g_sw.m.own ? ", your own save" : "") + " (own marks " + std::to_string(g_own_marks) + "), old planets " +
             std::to_string(g_sw.old_planets) + "\n";
    {
        std::string cs, ch, cp;
        s += last_coop_world(cs, ch, cp) ? "continue: " + cp + " in " + cs + " (" + ch + "'s world), loads " +
                                               std::to_string(g_continues) + "\n"
                                         : "continue: none (loads " + std::to_string(g_continues) + ")\n";
    }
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
    if (g_intros_ended || g_intros_at_once || g_movies_stopped || g_intro_returns || menu_movie_playing()) {
        snprintf(b, sizeof b, "menu intro ended %u (not started %u), menu splash hidden %u, start-up video stopped %u (playing %d), "
                 "menu intro ended at the return %u\n",
                 g_intros_ended, g_intros_at_once, g_splash_hidden, g_movies_stopped, (int)menu_movie_playing(), g_intro_returns);
        s += b;
    }
    return s;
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

static int c_worldfix(void*, int argc, const char* const* argv, SkOut* out)
{
    struct Sw {
        const char* name;
        bool* on;
    } sw[] = {{"busy_slot", &slotfs::g_busy_fix},       {"slot_match", &slotfs::g_match_fix},
              {"write_check", &slotfs::g_write_fix},    {"share_drop_peer", &g_drop_peer_fix},
              {"share_one_save", &g_one_save_fix},      {"load_in_editor", &g_editor_load_fix}};
    if (argc > 2 && !strcmp(argv[1], "queue")) { // tests: several guests wait for the world at once
        for (int i = 2; i < argc; i++) {
            std::string err;
            share_with((uint8_t)atoi(argv[i]), err, true);
        }
        H->out_printf(out, "queued %d share(s)\n", argc - 2);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "failpeer")) { // tests (BUG-1505): the next share_now to that peer fails once
        g_fail_peer = atoi(argv[2]);
        H->out_printf(out, "the next share to player %d fails once\n", g_fail_peer);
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
    if (argc > 2 && !strcmp(argv[1], "menusettle")) { // tests (BUG-1435): the galaxy menu's settle before a queued load, s
        g_menu_settle = atof(argv[2]);
        H->out_printf(out, "galaxy menu settle before a load %.1f s\n", g_menu_settle);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "autoload")) { // tests: auto_load_world of coop.ini
        g_auto_load = atoi(argv[2]) != 0;
        H->out_printf(out, "auto_load_world %d\n", g_auto_load ? 1 : 0);
        return 0;
    }
    if (argc > 2 && !strcmp(argv[1], "devbusy")) { // tests (BUG-1537): simulate minimized / D3D9 device lost
        g_test_device_busy = atoi(argv[2]) != 0;
        H->out_printf(out, "device busy test %d\n", g_test_device_busy ? 1 : 0);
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

bool current_save_is_autosave()
{
    return g_save_req_tracker.active_req != 0;
}

} // namespace world
#endif // !WORLD_PENDING_TEST_ONLY && !WORLD_DRAIN_TEST_ONLY
