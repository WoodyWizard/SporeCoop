// World sharing between host and guests (save folder transfer).
#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#ifndef SPORECOOP_WORLD_PORTABLE_ONLY
#include "net/session.h"
#include "sporekit.h"
#endif

namespace world {

// BUG-1672 (#3): Guest console cheat guard policy (portable helpers for hooks and unit tests).
inline std::string cheat_first_word_lower(const char* line)
{
    std::string out;
    if (!line)
        return out;
    const char* p = line;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        ++p;
    while (*p && *p != ' ' && *p != '\t' && *p != '\r' && *p != '\n' && *p != ';' && out.size() < 64) {
        char c = *p++;
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
        out.push_back(c);
    }
    return out;
}
inline bool cheat_blocked_for_guest(const char* line)
{
    std::string cmd = cheat_first_word_lower(line);
    if (cmd.empty())
        return false;
    static const char* const kBlocked[] = {
        "moremoney",          "adddna",         "spacecreate",  "unlocksuperweapons",
        "refillmotives",      "setconsequencetrait", "levels",  "evoadvantage",
        "freedom",            "settime",        "rename",       "setarchetype",
        "setcapital",         "capturecity",    "destroycity",  "addspice",
        "givespice",          "unlockall",      "killallhints",
    };
    for (const char* b : kBlocked)
        if (cmd == b)
            return true;
    return false;
}
inline bool cheat_is_consequence_trait(const char* line)
{
    return cheat_first_word_lower(line) == "setconsequencetrait";
}

// BUG-2144 / BUG-2259: Correlates posted mod saves (non-zero autosave request token vs 0 for non-autosave posts,
// separated by legacy 0x1CD20F0 vs silent 0x0689C9B9 channel) across SaveGame_MessageHandler acceptance/drop and
// confirmed SaveGame writes (on_host_save), so manual saves, world-share saves, dropped/failed posts, external
// quit saves, and snapshots never confirm an autosave request.
struct SaveReqTracker {
    struct Queued {
        uint64_t req = 0;
        uint64_t posted_ms = 0;
        bool silent = false;
    };
    static constexpr uint64_t kPostTtlMs = 2000;
    static constexpr size_t kMaxQueued = 16;

    std::vector<Queued> queued;
    uint64_t active_req = 0;
    uint64_t confirmed_req = 0;

    void prune(uint64_t now_ms)
    {
        while (!queued.empty() && now_ms - queued.front().posted_ms > kPostTtlMs)
            queued.erase(queued.begin());
    }

    void on_posted(uint64_t req, uint64_t now_ms, bool handler_hooked, bool silent = false)
    {
        prune(now_ms);
        if (!handler_hooked) {
            active_req = req;
            return;
        }
        if (queued.size() >= kMaxQueued)
            queued.erase(queued.begin());
        queued.push_back({req, now_ms, silent});
    }

    bool on_handler(uint64_t now_ms, bool drops, uint64_t& popped_req, bool silent = false)
    {
        prune(now_ms);
        popped_req = 0;
        auto it = queued.begin();
        while (it != queued.end() && it->silent != silent)
            ++it;
        bool ours = (it != queued.end());
        if (ours) {
            popped_req = it->req;
            queued.erase(it);
        }
        if (!drops)
            active_req = popped_req;
        return ours;
    }

    void on_external_handler(bool drops)
    {
        if (!drops)
            active_req = 0;
    }

    void on_silent_finished(bool wrote_ok)
    {
        if (!wrote_ok)
            active_req = 0;
    }

    void on_host_save()
    {
        if (active_req != 0) {
            confirmed_req = active_req;
            active_req = 0;
        }
    }
};

// BUG-2259: A save posted at saved_at is confirmed once either its legacy "game saved" box appeared
// (box_seen_at >= saved_at) or a synchronous silent save (0x0689C9B9) finished a campaign write
// (silent_done_at >= saved_at).
inline bool save_confirmed(uint64_t saved_at, uint64_t box_seen_at, uint64_t silent_done_at)
{
    if (saved_at == 0)
        return true;
    return box_seen_at >= saved_at || silent_done_at >= saved_at;
}

#ifndef SPORECOOP_WORLD_PORTABLE_ONLY

void init(const SkHost* host, SkMod* mod, std::function<void(const std::string&)> feed);
// Registers a stage Rivals active() query for a mode (e.g. modes::kCiv) so world sharing does not
// link upward into stage Rivals modules.
void set_rivals_active_query(uint32_t mode, bool (*fn)());
// host: queue the current save folder for a guest (optionally save the game first)
// tag: given back to the share-failed callback (coop.cpp: the guest's join serial, BUG-0231)
bool share_with(uint8_t peer, std::string& err, bool save_first = false, uint32_t tag = 0);
// host: a queued share failed for good ("cannot share the world"); planet_missing: the played
// planet had no file after 3 saves. Called from tick(); not for shares dropped with their player
void set_share_failed(void (*f)(uint8_t peer, uint32_t tag, bool planet_missing));
bool share_now(uint8_t peer, std::string& err);
// host (BUG-1434): the guest takes a share of the played planet alone (its world family 1.1 or newer, coop.cpp)
void set_planet_only_probe(bool (*probe)(uint8_t peer));
// host (BUG-0754): seconds since a world share to this guest was asked for (the save, the transfer and the guest's load
// follow), a large number when none
double since_share(uint8_t peer);
// host (BUG-1435): how many shares were asked for this peer (share_with, every caller): a new one changes it
uint32_t share_serial(uint8_t peer);
// host (BUG-1336): a world share to this guest is on its way: waiting for its save, being sent, or not acknowledged yet
bool share_in_flight(uint8_t peer);
// host (BUG-1577): non-null reason while the host's Pause Menu, Sporepedia, or an exit/modal dialog is open
const char* share_pause_block_reason();
void note_pause_share_wait(uint8_t peer, const char* why);
// host (BUG-1578): skip post-editor full-galaxy world reloads in Space (both Together and Rivals)
bool space_editor_no_reload_fix();
void note_space_editor_skip(uint8_t peer, uint32_t mode);
// the game's own save (pause menu "Save"); also works on planets in space.
// BUG-2144: non-zero autosave_req tags an autosave post so confirmed_autosave_req() proves its write.
bool save_game(std::string& err, uint64_t autosave_req = 0);
uint64_t confirmed_autosave_req();
// the game's quit message 0x4715068 (save and leave the stage for the galaxy menu); refused in an adventure (BUG-0854)
bool post_quit_to_menu(std::string& err);
extern bool g_box_hold; // tests (BUG-0482): our save's "game saved" box is not confirmed while set
bool saved_box_up();     // the "game saved" box of our last save is up (seen, watched)
// BUG-1365: the game takes a Save message now (its last save finished: SaveGame_Allowed set, its clock stopped)
bool save_may_start();
extern unsigned g_saves_too_early; // tests: saves refused because the game's last save was still finishing
extern unsigned g_saves_dropped, g_saves_reposted, g_saves_lost; // tests (BUG-1413): Save messages the game dropped, made again, given up
bool post_player_save(); // tests (BUG-1413): the Save message as the pause menu posts it
// coop.cpp: why the game must not save now (an editor opens or is open, a mode switch is pending),
// nullptr when it may
void set_save_blocker(const char* (*probe)());
// host: a save of ours is still being written (the game's editor waits for it: save_game)
bool save_busy();
// host: a share waits for its save (not posted yet)
bool save_pending();
// host: a world share waits because the Space stage saves only off a planet (BUG-0382)
bool share_waits_for_planet();
// the session ended: drop the shares and transfers queued for its players (BUG-0140)
void reset_shares();
// the session ended: drop the guest's queued loads of a received world and a half-received
// transfer (BUG-0074); the player's own coop.load stays
void on_session_end();
// guest: a world load waits (for the galaxy menu or for an editor to close): no own editor now
bool load_queued();
// BUG-1687 (#7): true while a world load is queued or recently initiated (for UDP keepalive grace during blocking kLoad)
bool load_in_progress(double now);
// BUG-1687 (#7): true on Host while any share is in flight or completed within the last 60 s (Guest may be in blocking load)
bool recent_share_out(double now);
extern bool g_share_reset_fix; // tests: `coop.fix core.share_reset off` = the old behaviour
// host: stream queued transfers (call every frame)
void tick(net::Session& s);
void guest_tick(); // guests: load a world that arrived while in an editor
// every frame, every role (BUG-1434): a save in a co-op copy while not a guest makes it the player's own (once a second)
void slot_tick(bool guest);
// BUG-1434: the slot the save database points to is a co-op copy: its folder name (GameN), whose world, the planet it
// was made for, and whether it is the player's own now (as slot_tick last saw it)
bool copy_origin(std::string& slot, std::string& host, std::string& planet, bool& own);
// BUG-1434: that copy's planet files other than the planet it was made for (0: a share of one planet, 0.7.17)
int copy_old_planets();
// BUG-1434 (world.continue_coop): saved co-op worlds in Game1..GameN (hidden from Spore's default Game0 galaxy menu
// after a restart). `list_coop_worlds()` finds every real planet save in non-Game0 slots (including planets saved
// outside `sporecoop.txt`'s original marker), newest first, with the active co-op slot's planet first.
struct CoopWorld {
    std::string slot, host, planet;
    bool own = false;
    uint64_t mtime = 0;
};
std::vector<CoopWorld> list_coop_worlds();
bool last_coop_world(std::string& slot_name, std::string& host, std::string& planet);
// loads it from the galaxy menu (the player's own load, as coop.load); `said` for the window / the console
bool continue_coop(std::string& said);
bool continue_coop_pick(const std::string& slot_name, const std::string& planet, std::string& said);
// true when Spore's save database currently points to a non-Game0 slot (e.g. Game1 after guest play) and Game0 exists
bool on_non_default_slot(std::string& slot_name);
// switch the galaxy menu's save database to `slot_name` (e.g. "Game0") outside the frame
bool switch_menu_slot(const std::string& slot_name, std::string& said);
// guest: handle MSG_WORLD_* messages
void on_message(uint8_t type, net::Reader& r, const std::string& host_name, const std::string& host_addr = "");
// BUG-0869 (0.8.0 WP-C): Cell warm reconnect receipt helpers.
// host: bump save generation on any game save so older receipts are invalidated
void on_host_save();
// host: hosting started (clears any guest-side receipt)
void on_host_start();
// host: validate a joining guest's resume receipt; if accepted, sends lightweight MSG_WORLD_DONE (kFlagResumed)
// without MSG_WORLD_OFFER and returns true; else logs, bumps warm_fallbacks, and returns false
bool try_warm_resume(net::Session& s, uint8_t peer, uint64_t receipt, const std::string& peer_name);
// guest: receipt to attach to HELLO when joining `addr` (0 if none, wrong host, left Cell, or switch off)
uint64_t resume_receipt_for_join(const std::string& addr);
std::string status();
// host: called with the files of a share before its offer goes out (creations: the species of the
// host's own creations first)
void set_share_hook(std::function<void(uint8_t peer, const std::vector<const std::vector<uint8_t>*>& files)> f);
// host: returns true while paced world_species_out bundles are still draining for peer (BUG-1704)
void set_species_busy_probe(std::function<bool(uint8_t peer)> f);
// guest: a world transfer in progress (bytes so far / total)
bool progress(uint32_t& got, uint32_t& total);
void set_auto_load(bool on);
// true while the local player controls something in a stage (coop.cpp): a load waits until the
// stage has been playable for a few seconds before it leaves it
void set_playing_probe(bool (*probe)());
// where the local player is (the adapter's place, coop.cpp): a share save waits 2 s after a change
void set_place_probe(uint32_t (*probe)());
// share_host: a received world of that host (dropped when the session ends, BUG-0074); "" for the
// player's own load (coop.load)
bool load_slot(const std::wstring& slot, const std::string& planet_file, std::string& err,
               const std::string& share_host = "");
// load Games\<slot_name>\<planet>.spo of the local profile (works from the galaxy menu)
bool load_local(const std::string& slot_name, const std::string& planet, std::string& err);
// BUG-0332: after a live Creature -> Tribe change the host loads its own share save once it has gone out
void host_reload_after_share();
uint32_t host_reloads();
bool host_reloading(); // BUG-0332: the host's reload of the new Tribe world runs (PF_RESYNC)

// the galaxy menu's intro cinematic GGE_Intro plays (docs/re/space.md 7.9; ~10 s starting ~16 s after
// the menu came up, its input lock drops all clicks on the menu); callable in the frame
bool menu_intro_playing();
bool menu_movie_playing(); // the start-up video plays (Movie::MovieSystem +0x34, BUG-1218)
// tests (BUG-0167): the galaxy menu intro starts in the first tick of the next stage (coop.introstage)
void arm_intro_in_stage();
// a cinematic or a caption of the game plays (cCinematicManager +0x2C): the HUD is hidden, an editor
// opened meanwhile came up without its interface (coop.cpp own editor)
bool cinematic_playing();
uint32_t cinematic_id(); // the playing cinematic's registry id (0: none), BUG-0656
// ends the cinematic that plays (EndCinematic: stop, release the input lock, post its end message);
// outside the frame. True if one played (BUG-0404: a cinematic left playing in an editor keeps it
// without its buttons)
bool end_cinematic(const char* where);
// the game time stands (cGameTimeManager +0x48 bit 0): the pause menu, the Sporepedia, My Collections,
// a planner (busy.h kPaused); callable in the frame
bool time_paused();
// BUG-1101: the game's pause reasons counted now (cGameTimeManager +0x4C map, +0x68 counts; non-zero ones), the count
// of one, and the game's own Pause / Resume of one (docs/re/tribe.md#tribe-game-time-pauses); callable in the frame
std::vector<std::pair<uint32_t, int>> pause_reasons();
void time_pause(uint32_t reason, bool on);
// BUG-1101: the cinematic manager's own pause (+0x160: 0 none, 1 reason 0x4BF38A5, 2 reason 0x600C4AE), set by the
// cinematic scripts' "pause" step (message 0x46AC0AC) and lifted by "resume" (0x46AC986) or the cinematic's end
uint32_t cinematic_pause_slot();
// the game's own "resume" of that pause (MessageSend 0x46AC986: Resume of the slot's reason, the slot 0); outside
// the frame. True if the slot was set
bool cinematic_pause_resume();

// BUG-0225 (#159): the save file of the game being played, "<slot dir>\<planet>.spo" in lower case
// (UTF-8): the planet file alone is not unique (co-op worlds alternate between two slots of the same
// planet, BUG-0035, and the guest's own copy can be beside them). "" = unknown (a menu: "SaveGame",
// snapshot.spo, no save database). Not for every frame (it asks the resource database).
std::string current_game_key();
// BUG-0225: called after a received world was written into a slot (lower-case dir, UTF-8, no
// trailing '\'): the game that was in that slot no longer exists as it was
void set_slot_replaced_hook(void (*fn)(const std::string& dir));

// True while the active SaveGame operation was initiated by a SporeCoop autosave request.
bool current_save_is_autosave();

#endif // SPORECOOP_WORLD_PORTABLE_ONLY

} // namespace world
