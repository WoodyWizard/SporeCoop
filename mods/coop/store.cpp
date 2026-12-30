// The per-player store on the host's disk (E1, BUG-1149): store.h, player_store.h.
#include "owner_claims.h"
#include "rivals_logic.h"
#ifndef STORE_ADOPT_ONLY
#include "store.h"

#include <windows.h>
#include <shlobj.h>

#include <cstdio>
#include <ctime>
#include <vector>

#include "fixes.h"
#include "game.h"
#include "modes.h"

namespace store {

static const SkHost* H;
static SkMod* M;
static Ctx C;

static std::vector<Feature>& features()
{
    static std::vector<Feature> v;
    return v;
}
bool add(Feature f)
{
    features().push_back(f);
    return true;
}

static pstore::StoreHost g_host;    // the open world's store, slot identity, open serial, and write queue (BUG-2127)
static pstore::NoticeLimiter g_size_notice_limit; // BUG-2123: rate-limit oversized store refusal notices
static uint64_t g_salt = 0;
static uint32_t g_adopted, g_told;

int64_t now_unix() { return (int64_t)time(nullptr); }

static std::wstring widen(const std::string& s)
{
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
    std::wstring w(n, 0);
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), w.data(), n);
    return w;
}

// <Spore>\Games-sporecoop-store (beside Games: never inside a slot, which a world share sends whole), "" unknown
static std::wstring root(bool make, uint32_t* err_out = nullptr)
{
    wchar_t p[MAX_PATH] = {};
    HRESULT hr = SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p); // profile-aware (hooked)
    if (FAILED(hr) || !p[0]) {
        if (err_out)
            *err_out = FAILED(hr) ? (uint32_t)hr : (uint32_t)ERROR_PATH_NOT_FOUND;
        return L"";
    }
    std::wstring d = std::wstring(p) + L"\\Spore\\Games-sporecoop-store";
    if (make)
        CreateDirectoryW(d.c_str(), nullptr);
    return d;
}

static std::wstring file_of(const std::string& world, bool make, uint32_t* err_out = nullptr)
{
    size_t s = world.find('/');
    if (s == std::string::npos || s == 0 || s + 1 >= world.size() ||
        world.find('/', s + 1) != std::string::npos) {
        if (err_out)
            *err_out = (uint32_t)ERROR_INVALID_NAME;
        return L"";
    }
    std::wstring r = root(make, err_out);
    if (r.empty())
        return L"";
    std::wstring dir = r + L"\\" + widen(world.substr(0, s));
    if (make)
        CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\" + widen(world.substr(s + 1)) + L".txt";
}

// BUG-1424 (NET-12 of the 0.7.15.5 audit): salt.txt was opened with FILE_SHARE_READ only and any failure to open it
// counted as "no file": a moment in which another program held it with write access (a sync or backup tool, an
// antivirus) made a new salt and wrote it over the old one, and every stored player of every world of this host had
// another key from then on (their stored things were never found again). A world's file the same: an empty store,
// written over the file at the next save. Now the files are opened with every share flag, only a file that is not
// there is missing, and one that cannot be read now is not replaced (pstore::salt_step / world_step): no keys / the
// world's store stays closed until it can be read. Off (`coop.fix store.unreadable_kept off`): as 0.7.16.
static bool g_unreadable_fix = true;
COOP_FIX_UNSAFE("store.unreadable_kept", "BUG-1424", g_unreadable_fix,
                "store: a salt or world file another program holds open is read (all share flags), and one that cannot be read now is never replaced (a new salt lost every stored player)");
// NET-3 (BUG-1499): a save that opened the world's store itself (the first save after a world got its name, or a save
// within a second of a load, before tick() opened it) collected at once, and every feature that holds a world's
// records (tribe.owners, civ.owners, the Space kept stores) skipped its save: the store they had read was another
// serial. Their records of that world were not written (Save and Quit then lost them). On: the features take the store
// opened by the save (Feature::opened) before the records are collected. Off (`coop.fix store.save_opened off`): as
// 0.7.16.1. tests: `coop.store hold` closes the store until the next save (as before a world has its name)
static bool g_save_opened_fix = true;
COOP_FIX("store.save_opened", "BUG-1499", g_save_opened_fix,
         "store: a save that opens the world's store itself writes the tribe / civ owners and the Space kept things too");
// NET-4 (BUG-1500): Tribe and Civ keep their owners' keys in world records only (tribe.owners, civ.owners), and a player
// without a record of its own is not written: after a reload those worlds had no stored players, so `coop.store adopt`
// printed "0 stored players named ..." and the join hint never came. On: every key the claims name gets a one-byte
// marker record (tribe.owner / civ.owner) that keeps its name; and adopt collects the renamed claims before it writes
// (the file had the old keys until the next game save). Off (`coop.fix store.owner_names off`): as 0.7.16.1
static bool g_owner_names_fix = true;
COOP_FIX("store.owner_names", "BUG-1500", g_owner_names_fix,
         "store: the owners of Tribe members and Civ cities keep their names in the store, so coop.store adopt and the "
         "join hint find them after a reload");
static DWORD g_read_error;      // the last failed read's error
static uint32_t g_unreadable_n; // reads that found a file unreadable (status `unreadable=`)

static pstore::Got read_file(const std::wstring& f, std::string& out)
{
    using pstore::Got;
    out.clear();
    DWORD share = g_unreadable_fix ? FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE : FILE_SHARE_READ;
    HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, share, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        g_read_error = GetLastError();
        bool gone = g_read_error == ERROR_FILE_NOT_FOUND || g_read_error == ERROR_PATH_NOT_FOUND;
        if (!gone && g_unreadable_fix)
            g_unreadable_n++;
        return gone || !g_unreadable_fix ? Got::Missing : Got::Unreadable;
    }
    LARGE_INTEGER sz{};
    bool sized = GetFileSizeEx(h, &sz) != 0;
    bool ok = sized && sz.QuadPart <= (LONGLONG)pstore::kMaxFileBytes;
    if (ok) {
        out.resize((size_t)sz.QuadPart);
        DWORD n = 0;
        ok = out.empty() || (ReadFile(h, out.data(), (DWORD)out.size(), &n, nullptr) && n == (DWORD)out.size());
        if (!ok && g_unreadable_fix) { // an I/O error now, not a damaged file
            g_read_error = GetLastError();
            sized = false;
        }
    } else if (!sized)
        g_read_error = GetLastError();
    CloseHandle(h);
    if (!sized && g_unreadable_fix) {
        out.clear();
        g_unreadable_n++;
        return Got::Unreadable;
    }
    if (!ok)
        out = "?"; // too big (or, off, unreadable): damaged
    return Got::Text;
}

// a temporary file next to it, then a replace: a crash mid-write leaves the old file (or the .tmp) whole
// replace false: the file is not replaced when it is there now (a new salt: BUG-1424)
static bool write_file(const std::wstring& f, const std::string& text, std::string& err, bool replace = true) // not a lab switch: a parameter (a new salt never replaces a file that came meanwhile)
{
    std::wstring tmp = f + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        err = "cannot create the file (error " + std::to_string(GetLastError()) + ")";
        return false;
    }
    DWORD n = 0;
    bool ok = WriteFile(h, text.data(), (DWORD)text.size(), &n, nullptr) && n == (DWORD)text.size();
    ok = FlushFileBuffers(h) && ok;
    CloseHandle(h);
    if (!ok) {
        err = "cannot write the file (error " + std::to_string(GetLastError()) + ")";
        DeleteFileW(tmp.c_str());
        return false;
    }
    if (!MoveFileExW(tmp.c_str(), f.c_str(), (replace ? MOVEFILE_REPLACE_EXISTING : 0) | MOVEFILE_WRITE_THROUGH)) {
        err = "cannot replace the file (error " + std::to_string(GetLastError()) + ")";
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

// this host profile's salt (salt.txt in the store folder; made once). 0 until known (also while salt.txt is there
// but cannot be read: read again at most every 2 s, BUG-1424)
static double g_salt_retry_at = -1;
static uint32_t g_salt_waits;
static uint64_t salt()
{
    if (g_salt)
        return g_salt;
    double now = H ? H->time_seconds() : 0;
    if (g_salt_retry_at >= 0 && now < g_salt_retry_at)
        return 0;
    std::wstring r = root(true);
    if (r.empty())
        return 0;
    std::wstring f = r + L"\\salt.txt";
    std::string t;
    unsigned long long v = 0;
    pstore::Got got = read_file(f, t);
    bool parsed = got == pstore::Got::Text && sscanf(t.c_str(), "sporecoop-store-salt %16llx", &v) == 1 && v;
    pstore::SaltStep step = pstore::salt_step(got, parsed, g_unreadable_fix);
    if (step == pstore::SaltStep::Use) {
        g_salt = v;
        g_salt_retry_at = -1;
        return g_salt;
    }
    if (step == pstore::SaltStep::NoKeys) {
        g_salt_retry_at = now + 2.0;
        if (g_salt_waits++ % 30 == 0)
            H->log(M, SK_WARN, "store: salt.txt is there but cannot be read now (error %lu): no stored player is looked up "
                               "until it can, the file stays (BUG-1424, %u tries)",
                   (unsigned long)g_read_error, g_salt_waits);
        return 0;
    }
    g_salt_retry_at = -1;
    if (g_unreadable_fix && got == pstore::Got::Text) { // there, no salt in it: kept for a look
        MoveFileExW(f.c_str(), (f + L".bad").c_str(), MOVEFILE_REPLACE_EXISTING);
        H->log(M, SK_WARN, "store: salt.txt holds no salt: a new one (the old file is salt.txt.bad, BUG-1424)");
    }
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    uint64_t x = (uint64_t)q.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32) ^ GetTickCount64() ^ (uint64_t)time(nullptr) << 20;
    x = pstore::digest(x, "salt");
    char b[64];
    snprintf(b, sizeof b, "sporecoop-store-salt %016llx\n", (unsigned long long)x);
    std::string err;
    if (!write_file(f, b, err, !g_unreadable_fix)) {
        if (g_unreadable_fix && GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES) {
            H->log(M, SK_WARN, "store: salt.txt came meanwhile (%s): read again (BUG-1424)", err.c_str());
            return 0; // (the next ask reads it)
        }
        H->log(M, SK_WARN, "store: no salt file (%s): the keys hold for this run only", err.c_str());
    }
    g_salt = x;
    return g_salt;
}

static bool is_client() { return C.sess && C.sess->role() == net::Role::Client; }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }

// BUG-1880: Galactic Adventures Play Mode and Adventure Editor (mode 0x1654C10 / state 0x21851EBE) are not
// campaign planet saves: never open or flush a campaign planet's per-player store while inside them, while
// keeping any already-open Space store intact across Space -> GA -> Space return.
static bool in_scenario_mode()
{
    uint32_t m = game::mode_id();
    return m == modes::kScenario || m == 0x21851EBEu;
}

std::string key_of(uint8_t id)
{
    if (!C.sess || !is_host())
        return "";
    if (id == C.sess->my_id())
        return "host";
    std::string k = C.sess->player_key(id);
    uint64_t s = salt();
    return k.empty() || !s ? "" : pstore::stable_key(s, k);
}

pstore::Store* world() { return (g_host.open && !in_scenario_mode()) ? &g_host.cur : nullptr; }
uint32_t serial() { return g_host.serial; }
bool unreadable() { return g_host.is_unreadable(); }

#else
namespace store {
#endif
uint32_t saves() { return g_host.saves; }
double since_save()
{
    if (!H || in_scenario_mode())
        return -1.0;
    return g_host.since_save(H->time_seconds());
}
uint32_t campaign_saves() { return g_host.last_campaign_save.seq; }
std::string last_saved_world() { return g_host.last_campaign_save.world; }
double last_saved_at() { return g_host.last_campaign_save.at; }
std::string world_name() { return g_host.open ? g_host.cur.world : ""; }

// BUG-2215: Keep path resolution failure distinct from confirmed file absence on disk.
static pstore::Got read_world_cb(const std::string& w, std::string& text)
{
    uint32_t path_err = 0;
    std::wstring f = file_of(w, false, &path_err);
    pstore::Got got = pstore::read_resolved_world(f, text, read_file);
    if (f.empty()) {
        g_read_error = path_err;
        if (g_unreadable_fix)
            g_unreadable_n++;
    }
    return got;
}
#ifndef STORE_ADOPT_ONLY
static void on_unreadable_cb(const std::string& w)
{
    if (H && M)
        H->log(M, SK_WARN, "store: the file of world '%s' cannot be read now (error %lu): its store stays closed and "
                           "is read again, the file is not written (BUG-1424)",
               w.c_str(), (unsigned long)g_read_error);
}
static void on_recovered_cb(const std::string& w)
{
    if (H && M)
        H->log(M, SK_INFO, "store: the file of world '%s' can be read again (BUG-1424)", w.c_str());
}
static void on_bad_cb(const std::string& w, pstore::Parsed p)
{
    std::wstring f = file_of(w, false);
    if (!f.empty())
        MoveFileExW(f.c_str(), (f + L".bad").c_str(), MOVEFILE_REPLACE_EXISTING); // kept for a look; a new one follows
    if (H && M)
        H->log(M, SK_WARN, "store: the file of world '%s' is %s: an empty store (the file moved to .bad)", w.c_str(),
               pstore::parsed_name(p));
}
static void on_opened_cb(const std::string& w, bool has, pstore::Parsed p)
{
    if (H && M)
        H->log(M, SK_INFO, "store: world '%s' opened: %u players, %u records (%s)", w.c_str(),
               (unsigned)g_host.cur.players.size(), (unsigned)g_host.cur.records(),
               has ? pstore::parsed_name(p) : "no file");
}

static bool open_world(const std::string& w)
{
    double now = H ? H->time_seconds() : 0.0;
    return g_host.open_world(w, now, g_unreadable_fix, read_world_cb, on_unreadable_cb, on_recovered_cb, on_bad_cb,
                             on_opened_cb);
}

void tick(std::string_view resolved_slot)
{
    double now = H ? H->time_seconds() : 0.0;
    g_host.tick(resolved_slot, modes::current_world_name(), is_client(), in_scenario_mode(), now, g_unreadable_fix,
                read_world_cb, on_unreadable_cb, on_recovered_cb, on_bad_cb, on_opened_cb);
}

static bool commit_write(const std::string& world, const std::string& text)
{
    std::wstring f = file_of(world, true);
    if (f.empty())
        return false;
    std::string err;
    if (write_file(f, text, err)) {
        g_host.writes++;
        if (H && M)
            H->log(M, SK_INFO, "store: world '%s' written (%u bytes)", world.c_str(), (unsigned)text.size());
        return true;
    } else {
        g_host.write_fails++;
        g_host.last_error = err;
        if (H && M)
            H->log(M, SK_WARN, "store: world '%s' NOT written: %s", world.c_str(), err.c_str());
        return false;
    }
}
static void write_job(void*)
{
    pstore::StoreHost::PendingWrite j;
    if (!g_host.take_pending_checked(j))
        return;
    commit_write(j.world, j.text);
}

void flush_pending()
{
    pstore::StoreHost::PendingWrite j;
    if (!g_host.take_pending_for_unload(j))
        return;
    commit_write(j.world, j.text);
}

static bool write_now(bool force, bool sync = false)
{
    if (!g_host.open || g_host.cur.world.empty())
        return false;
    std::wstring f = file_of(g_host.cur.world, true);
    if (f.empty()) {
        g_host.write_fails++;
        g_host.last_error = "store path unavailable";
        return false;
    }
    bool file_exists = GetFileAttributesW(f.c_str()) != INVALID_FILE_ATTRIBUTES;
    std::string encoded;
    auto prep = g_host.prepare_write(force, file_exists, now_unix(), encoded);
    if (prep == pstore::StoreHost::WritePrep::TooLarge) {
        if (H && M)
            H->log(M, SK_WARN, "store: world '%s' NOT written: %s (previous file kept)", g_host.cur.world.c_str(),
                   g_host.last_error.c_str());
        double now = H ? H->time_seconds() : 0.0;
        if (C.notice && g_size_notice_limit.allow(now, g_host.cur.world + ":file_limit"))
            C.notice("SporeCoop store could not be saved because it exceeds the 8 MiB limit; previous save file was kept.");
        return false;
    }
    if (prep == pstore::StoreHost::WritePrep::CollectionFailed) {
        if (H && M)
            H->log(M, SK_WARN, "store: world '%s' NOT written: %s (previous file kept)", g_host.cur.world.c_str(),
                   g_host.last_error.c_str());
        return false;
    }
    if (prep != pstore::StoreHost::WritePrep::Ready)
        return prep == pstore::StoreHost::WritePrep::SkipEmpty;
    if (sync || !H)
        return g_host.write_sync(encoded, commit_write);
    if (g_host.queue_pending(std::move(encoded)))
        H->run_outside_frame(write_job, nullptr);
    return true;
}

void mark_owners(pstore::Store& s, const char* marker, const std::vector<std::string>& keys, int64_t now)
{
    if (!g_owner_names_fix) {
        s.mark_owners(marker, {}, now);
        return;
    }
    pstore::Store::CollectScope scope(s);
    std::map<std::string, std::string> owners;
    for (auto& k : keys)
        if (pstore::key_ok(k) && k != "host")
            owners[k] = "";
    if (C.sess && is_host()) {
        for (auto& p : C.sess->players()) {
            std::string pk = key_of(p.id);
            if (!pstore::key_ok(pk))
                continue;
            s.protect_player(pk);
            if (auto it = owners.find(pk); it != owners.end())
                it->second = p.name;
        }
    }
    s.mark_owners(marker, owners, now);
}

// the world's store was just opened by a save (BUG-1499): the features take it before the save's records are collected
static void opened_by_save()
{
    if (!g_save_opened_fix || !g_host.open)
        return;
    for (auto& f : features())
        if (f.opened)
            f.opened();
}

static void collect()
{
    int64_t now = now_unix();
    g_host.cur.clear_collection_error();
    // BUG-2170: stage all feature records and marker writes before pruning once, protect connected
    // players, and update `seen` only from real session activity or actual mutations.
    pstore::Store::CollectScope scope(g_host.cur);
    std::vector<std::pair<std::string, std::string>> active_players;
    if (C.sess && is_host()) {
        const uint8_t my_id = C.sess->my_id();
        for (const auto& p : C.sess->players()) {
            std::string pk = key_of(p.id);
            if (!pstore::key_ok(pk))
                continue;
            g_host.cur.protect_player(pk);
            active_players.push_back({std::move(pk), p.id == my_id ? std::string() : p.name});
        }
    }
    for (auto& f : features())
        if (f.save)
            f.save(g_host.cur, now);
    for (const auto& [pk, pname] : active_players)
        g_host.cur.touch(pk, pname, now);
}

void after_save(std::string_view resolved_slot)
{
    if (!H)
        return;
    // BUG-2005: write synchronously inside after_save() so Save & Quit cannot discard a deferred task via drop_tasks_in().
    g_host.after_save(
        resolved_slot, modes::current_world_name(), is_client(), in_scenario_mode(), H->time_seconds(),
        g_unreadable_fix, read_world_cb, on_unreadable_cb, on_recovered_cb, on_bad_cb, on_opened_cb,
        [] { opened_by_save(); }, [] { collect(); }, [] { return write_now(false, true); });
}

// lifecycle-exempt: no state of the player: only the host's hint (the name fallback), called from player_join
void on_player_join(uint8_t id)
{
    if (!is_host() || !world() || id == C.sess->my_id())
        return;
    std::string k = key_of(id), name = C.sess->name_of(id);
    if (k.empty() || g_host.cur.players.count(k))
        return;
    auto cand = g_host.cur.by_name(name, k);
    // a stored player of the name that is here under another key is somebody else's
    for (auto& p : C.sess->players())
        if (p.id != id)
            std::erase(cand, key_of(p.id));
    if (cand.empty())
        return;
    g_told++;
    std::string t = name + " joined from a game this world does not know (another PC or a new install?). If it is the "
                           "same player, `coop.store adopt " + name + "` in the host's console gives them their saved things";
    H->log(M, SK_INFO, "store: %s", t.c_str());
    if (C.notice)
        C.notice(t);
}

static void say_status(SkOut* out)
{
    H->out_printf(out, "store: world=%s open=%d serial=%u parsed=%s players=%u records=%u reads=%u writes=%u fails=%u bad=%u saves=%u adopted=%u told=%u since_save=%.0f unreadable=%u opened_by_save=%u hold=%d\n",
                  g_host.cur.world.empty() ? "-" : g_host.cur.world.c_str(), (int)g_host.open, g_host.serial,
                  pstore::parsed_name(g_host.parsed), (unsigned)g_host.cur.players.size(),
                  (unsigned)g_host.cur.records(), g_host.reads, g_host.writes, g_host.write_fails, g_host.bad_files,
                  g_host.saves, g_adopted, g_told, since_save(), g_unreadable_n, g_host.opened_by_save,
                  (int)g_host.test_hold);
    if (!g_host.last_error.empty())
        H->out_printf(out, "  last error: %s\n", g_host.last_error.c_str());
    for (auto& [f, r] : g_host.cur.wrecs)
        H->out_printf(out, "  world %s v%u %u bytes\n", f.c_str(), r.ver, (unsigned)r.data.size());
    for (auto& [k, p] : g_host.cur.players) {
        std::string here = "-";
        if (C.sess && is_host())
            for (auto& pl : C.sess->players())
                if (key_of(pl.id) == k)
                    here = std::to_string(pl.id);
        H->out_printf(out, "  player '%s' id=%s seen=%lld:", p.name.c_str(), here.c_str(), (long long)p.seen);
        for (auto& [f, r] : p.recs)
            H->out_printf(out, " %s v%u %uB", f.c_str(), r.ver, (unsigned)r.data.size());
        H->out_printf(out, "\n");
    }
}

#endif
// Legacy handoff keys live only inside the Rivals world record. They must never become store player keys.
static bool rivals_has_owner(const pstore::Store& s, const std::string& key)
{
    const auto* rec = s.get_world("rivals.state");
    rivals::PersistedWorld saved;
    return rec && rec->ver == 1 && saved.decode(rec->data) && saved.has_owner(key);
}

static bool rivals_has_marker_owner(const rivals::PersistedWorld& rw, const std::string& key)
{
    if (rw.chronicle_by_key.count(key))
        return true;
    for (const auto& [kp, r] : rw.rel_by_key) {
        (void)r;
        if (kp.first == key || kp.second == key)
            return true;
    }
    for (const auto& e : rw.history)
        if (e.player_key == key)
            return true;
    return false;
}

static bool same_store_contents(const pstore::Store& a, const pstore::Store& b)
{
    if (a.wrecs != b.wrecs || a.players.size() != b.players.size())
        return false;
    for (const auto& [k, pa] : a.players) {
        auto it = b.players.find(k);
        if (it == b.players.end() || pa.name != it->second.name || pa.recs != it->second.recs)
            return false;
    }
    return true;
}

static bool stage_world_claims_adopt(pstore::Store& s, const std::string& rec_name, bool two_lists,
                                     const std::string& from, const std::string& to)
{
    const auto* rec = s.get_world(rec_name);
    if (!rec || rec->ver != 1)
        return true;
    pstore::In in(rec->data);
    std::vector<claims::Spot> first, second;
    if (!claims::get_spots(in, first))
        return true;
    if (two_lists && !claims::get_spots(in, second))
        return true;
    if (!in.end())
        return true;
    bool changed = false;
    for (auto& sp : first)
        if (sp.key == from) {
            sp.key = to;
            changed = true;
        }
    for (auto& sp : second)
        if (sp.key == from) {
            sp.key = to;
            changed = true;
        }
    if (!changed)
        return true;
    pstore::Out o;
    claims::put_spots(o, first);
    if (two_lists)
        claims::put_spots(o, second);
    auto st = s.put_world_checked(rec_name, 1, std::move(o.d));
    if (st == pstore::Store::PutStatus::Invalid || st == pstore::Store::PutStatus::TooLarge) {
        s.fail_collection("world record '" + rec_name + "' exceeds store limits during adopt");
        return false;
    }
    return true;
}

static bool stage_rivals_world_adopt(pstore::Store& s, const std::string& from, const std::string& to,
                                     const std::string& to_name, int64_t now, bool require_present)
{
    const auto* rec = s.get_world("rivals.state");
    if (!rec || rec->ver != 1)
        return !require_present;
    rivals::PersistedWorld rw;
    if (!rw.decode(rec->data))
        return !require_present;
    if (!rw.has_owner(from))
        return !require_present;
    rw.adopt_key(from, to);
    if (rw.has_owner(from))
        return false;
    auto st = s.put_world_checked("rivals.state", 1, rw.encode());
    if (st == pstore::Store::PutStatus::Invalid || st == pstore::Store::PutStatus::TooLarge) {
        s.fail_collection("rivals.state exceeds store limits during adopt");
        return false;
    }
    if (g_owner_names_fix && to != "host" && pstore::key_ok(to) && rivals_has_marker_owner(rw, to)) {
        pstore::Store::CollectScope scope(s);
        s.protect_player(to);
        if (C.sess && is_host()) {
            for (const auto& p : C.sess->players()) {
                std::string pk = key_of(p.id);
                if (pstore::key_ok(pk))
                    s.protect_player(pk);
            }
        }
        const bool existed = s.players.count(to) != 0;
        s.put(to, to_name, "rivals.owner", 1, {1}, now, false, !existed);
    }
    return true;
}

// BUG-2140: 4-stage transactional adoption (discovery -> staged snapshot -> synchronous persistence -> publication).
struct AdoptPlan {
    int target_id = -1;
    std::string target_name;
    std::string to;
    std::string source_label;
    std::string from;
    Feature* handoff = nullptr; // non-null: legacy Rivals handoff; null: ordinary store adoption
    pstore::Store handoff_base; // refreshed store snapshot from rivals.state discovery
};

// Stage 1: Candidate discovery. Validates slot/session/target and resolves a unique source without leaving
// any discovery side effects in g_host.cur or mutating live feature state.
static bool discover_adopt_candidate(int argc, const char* const* argv, SkOut* out, std::string_view resolved_slot,
                                     int64_t now, AdoptPlan& plan)
{
    if (!is_host() || !world() || argc < 3) {
        H->out_printf(out, "usage (host, a world open): coop.store adopt <player name> [<stored name> | name:<legacy name>]\n");
        return false;
    }
    // BUG-2150: console commands pump before frame ticks; refuse adoption before any feature callback
    // unless the live resolved slot matches the verified open store.
    const std::string resolved = pstore::world_of_game_key(resolved_slot);
    if (!g_host.matches_open(resolved)) {
        H->out_printf(out, "store: open world '%s' does not match current slot '%s': retry after the world refreshes\n",
                      g_host.cur.world.empty() ? "-" : g_host.cur.world.c_str(),
                      resolved.empty() ? "(unresolved)" : resolved.c_str());
        return false;
    }
    int id = -1;
    for (auto& p : C.sess->players())
        if (p.name == argv[2]) {
            if (id >= 0) {
                H->out_printf(out, "more than one player named '%s' in the session: nothing moved\n", argv[2]);
                return false;
            }
            id = p.id;
        }
    if (id < 0) {
        H->out_printf(out, "no player named '%s' in the session\n", argv[2]);
        return false;
    }
    const std::string to = key_of((uint8_t)id);
    if (to.empty()) {
        H->out_printf(out, "store: player key for '%s' is unavailable (salt unreadable?): nothing moved\n", argv[2]);
        return false;
    }
    const std::string source = argc > 3 ? argv[3] : argv[2];
    const bool exact_legacy = argc > 3 && source.starts_with("name:");
    const auto legacy = exact_legacy ? source : "name:" + source;
    std::vector<std::string> cand;
    if (!exact_legacy && id != C.sess->my_id()) {
        cand = g_host.cur.by_name(source, to);
        for (auto& p : C.sess->players())
            if (p.id != id)
                std::erase(cand, key_of(p.id));
    }

    Feature* handoff = nullptr;
    pstore::Store handoff_base;
    for (auto& f : features()) {
        if (std::string_view(f.name) != "rivals.state" || !f.save || !f.adopt)
            continue;
        if (const auto* rec = g_host.cur.get_world(f.name); rec && rec->ver != 1)
            break;
        // Probe rivals.state against a rollback-protected copy so ambiguous/aborted discovery never pollutes g_host.cur.
        pstore::Store probe_baseline = g_host.cur;
        if (f.opened)
            f.opened();
        f.save(g_host.cur, now);
        if (rivals_has_owner(g_host.cur, legacy)) {
            cand.push_back(legacy);
            handoff = &f;
            handoff_base = g_host.cur;
        }
        g_host.cur = std::move(probe_baseline);
        break;
    }
    if (cand.size() != 1) {
        H->out_printf(out, "%u stored players named '%s' not in the session: nothing moved%s\n", (unsigned)cand.size(),
                      source.c_str(), handoff ? " (use name:<legacy name> to select the Rivals handoff)" : "");
        return false;
    }
    plan.target_id = id;
    plan.target_name = argv[2];
    plan.to = to;
    plan.source_label = source;
    plan.from = cand[0];
    plan.handoff = handoff;
    if (handoff)
        plan.handoff_base = std::move(handoff_base);
    return true;
}

// Stage 2: Staged adoption. Builds the candidate post-adoption Store in g_host.cur (caller holds baseline for rollback)
// without invoking any live feature adopt callback, role change, or broadcast.
static bool stage_adopt_snapshot(const AdoptPlan& plan, int64_t now)
{
    if (plan.handoff) {
        g_host.cur = plan.handoff_base;
        g_host.cur.clear_collection_error();
        if (!stage_rivals_world_adopt(g_host.cur, plan.from, plan.to, plan.target_name, now, true))
            return false;
        return !g_host.cur.collection_failed();
    }

    g_host.cur.clear_collection_error();
    {
        pstore::Store::CollectScope scope(g_host.cur);
        g_host.cur.protect_player(plan.from);
        g_host.cur.protect_player(plan.to);
        if (C.sess && is_host()) {
            for (const auto& p : C.sess->players()) {
                std::string pk = key_of(p.id);
                if (pstore::key_ok(pk))
                    g_host.cur.protect_player(pk);
            }
        }
        if (g_owner_names_fix) {
            collect();
            if (g_host.cur.collection_failed())
                return false;
        }
        if (!g_host.cur.adopt(plan.from, plan.to, plan.target_name, now))
            return false;
        if (!stage_rivals_world_adopt(g_host.cur, plan.from, plan.to, plan.target_name, now, false))
            return false;
        if (!stage_world_claims_adopt(g_host.cur, "tribe.owners", false, plan.from, plan.to))
            return false;
        if (!stage_world_claims_adopt(g_host.cur, "civ.owners", true, plan.from, plan.to))
            return false;
        for (auto& f : features()) {
            if (f.stage_adopt && !f.stage_adopt(g_host.cur, plan.from, plan.to, now))
                return false;
            if (g_host.cur.collection_failed())
                return false;
        }
    }
    return !g_host.cur.collection_failed();
}

// Stage 3: Synchronous persistence of the staged snapshot. Rolls back g_host.cur on any refusal or commit failure.
static bool persist_adopt_snapshot(pstore::Store& baseline)
{
    if (!write_now(true, true)) {
        g_host.cur = std::move(baseline);
        return false;
    }
    return true;
}

// Stage 4: Publication. Runs ONLY after Stage 3 synchronously committed to disk.
static void publish_adopt(const AdoptPlan& plan, SkOut* out)
{
    if (plan.handoff) {
        plan.handoff->adopt(plan.from, plan.to);
    } else {
        const pstore::Store committed = g_host.cur;
        for (auto& f : features())
            if (f.adopt)
                f.adopt(plan.from, plan.to);
        if (g_owner_names_fix) {
            g_host.cur.clear_collection_error();
            collect();
            if (g_host.cur.collection_failed()) {
                g_host.cur = committed;
            } else if (!same_store_contents(g_host.cur, committed)) {
                if (!write_now(true, true))
                    g_host.cur = committed;
            }
        }
    }
    g_adopted++;
    H->out_printf(out, "the stored things of '%s' are %s's now\n", plan.source_label.c_str(), plan.target_name.c_str());
    H->log(M, SK_INFO, "store: the host gave the stored things of '%s' to %s (coop.store adopt)",
           plan.source_label.c_str(), plan.target_name.c_str());
}

static int adopt_command(int argc, const char* const* argv, SkOut* out, std::string_view resolved_slot)
{
    const int64_t now = now_unix();
    AdoptPlan plan;
    if (!discover_adopt_candidate(argc, argv, out, resolved_slot, now, plan))
        return 1;

    pstore::Store baseline = g_host.cur;
    if (!stage_adopt_snapshot(plan, now)) {
        if (g_host.cur.collection_failed()) {
            g_host.write_fails++;
            g_host.last_error = g_host.cur.collection_error();
        }
        g_host.cur = std::move(baseline);
        H->out_printf(out, plan.handoff ? "store: could not save Rivals adoption for '%s'\n"
                                        : "store: adopt failed for '%s': nothing moved\n",
                      plan.target_name.c_str());
        return 1;
    }

    if (!persist_adopt_snapshot(baseline)) {
        H->out_printf(out, plan.handoff ? "store: could not save Rivals adoption for '%s'\n"
                                        : "store: could not save adoption for '%s': nothing moved\n",
                      plan.target_name.c_str());
        return 1;
    }

    publish_adopt(plan, out);
    return 0;
}

int command(int argc, const char* const* argv, SkOut* out, std::string_view resolved_slot)
{
    std::string sub = argc > 1 ? argv[1] : "";
    if (sub.empty() || sub == "status") {
        say_status(out);
        return 0;
    }
    if (sub == "save") { // tests: as if the game saved now (the features' records, the file)
        if (is_client()) {
            H->out_printf(out, "a guest keeps no store\n");
            return 1;
        }
        if (in_scenario_mode()) {
            H->out_printf(out, "store: skipped in Galactic Adventures / Adventure Editor\n");
            return 1;
        }
        std::string w = pstore::world_of_game_key(resolved_slot);
        if (w.empty()) {
            H->out_printf(out, "store: current world slot is unresolved (save skipped)\n");
            return 1;
        }
        g_host.set_hold(false);
        if (!g_host.open || g_host.cur.world != w) {
            if (open_world(w)) {
                g_host.opened_by_save++;
                opened_by_save();
            }
        }
        if (!g_host.matches_open(w)) {
            H->out_printf(out, "store: %s could not be opened (save skipped)\n", w.c_str());
            return 1;
        }
        pstore::Store prev = g_host.cur;
        g_host.cur.clear_collection_error();
        collect();
        if (g_host.cur.collection_failed()) {
            g_host.write_fails++;
            g_host.last_error = g_host.cur.collection_error();
            g_host.cur = std::move(prev);
            H->out_printf(out, "store: %s NOT written (%s; previous snapshot kept)\n", g_host.cur.world.c_str(),
                          g_host.last_error.c_str());
            return 1;
        }
        if (!write_now(true)) {
            g_host.cur = std::move(prev);
            H->out_printf(out, "store: %s NOT written (%s; previous snapshot kept)\n", g_host.cur.world.c_str(),
                          g_host.last_error.c_str());
            return 1;
        }
        H->out_printf(out, "store: %s queued for writing\n", g_host.cur.world.c_str());
        return 0;
    }
    if (sub == "hold") { // tests (BUG-1499): close the store until the next save (a world without a name yet)
        if (is_client()) {
            H->out_printf(out, "a guest keeps no store\n");
            return 1;
        }
        g_host.set_hold(true);
        H->out_printf(out, "store: closed until the next save (save_opened %s)\n", g_save_opened_fix ? "on" : "off");
        return 0;
    }
    if (sub == "adopt")
        return adopt_command(argc, argv, out, resolved_slot);
#ifndef STORE_ADOPT_ONLY
    if (sub == "saltprobe") { // tests (BUG-1424): another program holds salt.txt open for writing while the salt is read
        if (!is_host()) {
            H->out_printf(out, "saltprobe: host only\n");
            return 1;
        }
        int gid = -1;
        for (auto& p : C.sess->players())
            if (p.id != C.sess->my_id())
                gid = p.id;
        std::wstring r = root(true), f = r + L"\\salt.txt";
        uint64_t before = salt();
        std::string kb = gid >= 0 ? key_of((uint8_t)gid) : "", tb, ta, td;
        auto raw = [&](std::string& t) { // the file's bytes, read with every share flag (as the fix does)
            bool fx = g_unreadable_fix;
            g_unreadable_fix = true;
            read_file(f, t);
            g_unreadable_fix = fx;
        };
        raw(tb);
        // as a sync or backup tool: read and write access, every share flag
        HANDLE hold = CreateFileW(f.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                  nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        g_salt = 0; // (as at the first ask of a run)
        g_salt_retry_at = -1;
        uint64_t during = salt();
        std::string kd = gid >= 0 ? key_of((uint8_t)gid) : "";
        if (hold != INVALID_HANDLE_VALUE)
            CloseHandle(hold);
        g_salt_retry_at = -1;
        uint64_t after = salt();
        std::string ka = gid >= 0 ? key_of((uint8_t)gid) : "";
        raw(ta);
        H->out_printf(out, "saltprobe: held=%d guest=%d salt_same=%d file_same=%d during=%s key_before=%s key_during=%s key_after=%s\n",
                      hold != INVALID_HANDLE_VALUE ? 1 : 0, gid, (int)(before && after == before), (int)(!tb.empty() && ta == tb),
                      during == before ? "same" : during ? "other" : "none", kb.empty() ? "-" : kb.c_str(),
                      kd.empty() ? "-" : kd.c_str(), ka.empty() ? "-" : ka.c_str());
        // the tests that follow get the salt of before back (the old side wrote a new one)
        if (!tb.empty() && ta != tb) {
            std::string err;
            write_file(f, tb, err);
        }
        g_salt = before;
        return 0;
    }
#endif
    if (sub == "reload") { // tests: read the open world's file again
        std::string w = g_host.cur.world;
        if (w.empty()) {
            H->out_printf(out, "no world open\n");
            return 1;
        }
        open_world(w);
        say_status(out);
        return 0;
    }
    H->out_printf(out, "usage: coop.store [status | save | adopt <player> [<stored name> | name:<legacy name>] | reload | saltprobe]\n");
    return 1;
}

#ifndef STORE_ADOPT_ONLY
void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
}

#endif
} // namespace store
