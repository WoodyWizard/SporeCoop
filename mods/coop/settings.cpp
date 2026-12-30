#include "settings.h"

#include <windows.h>
#include <shlobj.h>

#include <cctype>
#include <cstdio>
#include <cstring>

#include "fixes.h"
#include "i18n.h"
#include "lifecycle.h"
#include "net/protocol.h"
#include "rivals.h"

namespace settings {

static const SkHost* H;
static SkMod* M;
static Ctx C;

static HostState g_state; // host / alone world settings, sticky lobby defaults, pending edits, and unreadable retry (BUG-2153)

static Values g_host; // guest: the host's table
static bool g_host_sent[kCount];
static bool g_have_host = false, g_host_started = false;
static uint32_t g_msgs_in, g_msgs_out;

#define SAY(...) H->out_printf(out, __VA_ARGS__)

// NET-8 (BUG-1502): world_key() is empty unless this game plays a stage, so during the host's editor or a load the world
// closed: started() was false, a new player got in although late join was off, the Session settings unlocked, and a
// change made then was "for the next world" (g_pending), which the next world opened took (wrong when the host went
// from A's editor to the menu and loaded B). On: the open world stays open through an editor and a load (Ctx::
// holds_world) and closes only in the menu; the file is written atomically (.tmp, MoveFileEx). Off (`coop.fix
// settings.world_kept off`): as 0.7.16.1
static bool g_world_kept_fix = true;
COOP_FIX("settings.world_kept", "BUG-1502", g_world_kept_fix,
         "settings: the host's editor or a load keeps the session started (late join off and the session settings hold)");

// BUG-1558: switching Rivals vs Together preset automatically applies matching default Settings (friendly fire on,
// full solo DNA pace, per-player Civ money, co-op bonuses off for Rivals; Together restores defaults while preserving
// user/lobby settings), and all.friendly_fire is Scope::Live (toggleable mid-game).
// Off (SPORE_FIX_OFF=rivals.settings_preset): mode preset switch leaves settings untouched and all.friendly_fire is
// refused once a world is started (0.8.0.1 behaviour).
static bool g_rivals_preset_fix = true;
COOP_FIX("rivals.settings_preset", "BUG-1558", g_rivals_preset_fix,
         "rivals: apply default Settings preset on All rivals / All together switch and allow live all.friendly_fire toggle");

// BUG-1579: keep the lobby's Rivals mode preset (and lobby-configured settings for new worlds) sticky across 2nd/3rd/4th
// new worlds in the same lobby, while loading an existing Together save's stored settings cleanly without contaminating it.
static bool g_sticky_preset_fix = true;
COOP_FIX("rivals.sticky_preset", "BUG-1579", g_sticky_preset_fix,
         "settings: keep lobby Rivals preset and new-world defaults sticky across multiple new worlds without overwriting existing saves");

SESSION_STATE(
    "settings.lobby_preset", &g_sticky_preset_fix,
    [] { g_state.reset_lobby(); },
    []() -> size_t { return g_state.lobby_sticky ? 1 : 0; });

static bool is_client() { return C.sess && C.sess->role() == net::Role::Client; }
static bool is_host() { return C.sess && C.sess->role() == net::Role::Host; }

static std::string world_key()
{
    if (!C.playing || !C.playing() || !C.world_name)
        return "";
    std::string n = C.world_name();
    if (n.empty() || n == "SaveGame")
        return "";
    for (auto& c : n)
        c = (char)tolower((unsigned char)c);
    return n;
}

static std::wstring file_of(const std::string& world, bool make)
{
    wchar_t p[MAX_PATH] = {};
    if (world.empty() || FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p)) || !p[0]) // profile-aware (hooked)
        return L"";
    std::wstring d = std::wstring(p) + L"\\Spore\\SporeCoop";
    if (make)
        CreateDirectoryW(d.c_str(), nullptr);
    d += L"\\settings";
    if (make)
        CreateDirectoryW(d.c_str(), nullptr);
    char n[16];
    snprintf(n, sizeof n, "%08X", net::crc32_update(0, (const uint8_t*)world.data(), world.size()));
    return d + L"\\" + std::wstring(n, n + strlen(n)) + L".txt";
}

// BUG-2153: Distinguish confirmed missing files from open/sharing/read/truncation errors so a transient failure
// never replaces a saved world preset with defaults.
static FileRead load_file(const std::string& world, Values& out)
{
    out = g_state.defaults;
    if (world.empty())
        return FileRead::Missing;
    std::wstring f = file_of(world, false);
    if (f.empty())
        return FileRead::Unreadable;
    HANDLE h = CreateFileW(f.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        return (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) ? FileRead::Missing : FileRead::Unreadable;
    }
    FileRead fr = read_stream(world, g_state.defaults, out, [h](char* buf, size_t cap, size_t& got) {
        DWORD n = 0;
        if (!ReadFile(h, buf, (DWORD)cap, &n, nullptr))
            return false;
        got = (size_t)n;
        return true;
    });
    CloseHandle(h);
    return fr;
}

static void save()
{
    if (g_state.open_world.empty())
        return;
    std::wstring f = file_of(g_state.open_world, true);
    if (f.empty()) {
        H->log(M, SK_WARN, "settings: cannot write the file of world '%s'", g_state.open_world.c_str());
        return;
    }
    std::wstring tmp = f + L".tmp"; // BUG-1502: a crash mid-write leaves the old file
    const std::wstring& dst = g_world_kept_fix ? tmp : f;
    HANDLE h = CreateFileW(dst.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        H->log(M, SK_WARN, "settings: cannot write the file of world '%s'", g_state.open_world.c_str());
        return;
    }
    std::string s = format_file(g_state.open_world, g_state.cur);
    DWORD n = 0;
    bool ok = WriteFile(h, s.data(), (DWORD)s.size(), &n, nullptr) && n == (DWORD)s.size();
    ok = FlushFileBuffers(h) && ok;
    CloseHandle(h);
    if (!ok || (g_world_kept_fix &&
                !MoveFileExW(tmp.c_str(), f.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))) {
        if (g_world_kept_fix)
            DeleteFileW(tmp.c_str());
        H->log(M, SK_WARN, "settings: cannot write the file of world '%s'", g_state.open_world.c_str());
        return;
    }
    g_state.saved++;
}

static void broadcast()
{
    if (!is_host())
        return;
    net::Writer w;
    g_state.sent_started = started();
    write_msg(w, g_state.cur, g_state.sent_started);
    C.sess->broadcast_reliable(net::MSG_SETTINGS, w);
    g_msgs_out++;
}

void init(const SkHost* host, SkMod* mod, Ctx ctx)
{
    H = host;
    M = mod;
    C = std::move(ctx);
    Values defs;
    for (int i = 0; i < kCount; i++)
        if (kDefs[i].ini)
            defs.v[i] = clamp_value(i, H->config_int(M, "coop", kDefs[i].ini, kDefs[i].def));
    g_state.reset_defaults(defs);
    std::string d = diff_text(g_state.defaults, Values());
    H->log(M, SK_INFO, "settings: %d declared; coop.ini defaults %s", (int)kCount, d.empty() ? "as built in" : d.c_str());
}

void tick()
{
    const std::string k = world_key();
    const bool holds = C.holds_world && C.holds_world();
    const bool rivals_lobby = rivals::enabled() && rivals::lobby_any_rivals();
    const bool rivals_all_preset = rivals::enabled() && rivals::lobby_preset() == rivals::Preset::AllRivals;
    const double now = H ? H->time_seconds() : 0.0;
    g_state.tick(
        k, is_client(), is_host(), holds, g_world_kept_fix, g_sticky_preset_fix, rivals_lobby, rivals_all_preset, now,
        load_file, save, broadcast,
        [](const std::string& w) {
            H->log(M, SK_WARN,
                   "settings: file of world '%s' cannot be read now: keeping current preset and pending edits, retrying (BUG-2153)",
                   w.c_str());
        },
        [](const std::string& w) {
            H->log(M, SK_INFO, "settings: file of world '%s' can be read again (BUG-2153)", w.c_str());
        },
        [](const std::string& w, Opened o) {
            std::string d = diff_text(g_state.cur, Values());
            H->log(M, SK_INFO, "settings: world '%s' opened with %s values%s%s", w.c_str(),
                   o == Opened::Pending ? "the lobby's" : o == Opened::Stored ? "its stored" : "a new world's (coop.ini)",
                   d.empty() ? "" : ": ", d.c_str());
        });
}

void on_player_join(uint8_t id)
{
    if (!is_host() || id == C.sess->my_id() || g_state.is_unreadable())
        return;
    net::Writer w;
    write_msg(w, g_state.cur, started());
    C.sess->send_reliable_to(id, net::MSG_SETTINGS, w);
    g_msgs_out++;
}
LIFECYCLE_HOOK("settings.join", lifecycle::kPlayerJoin, -80, [](const lifecycle::Ctx& c) { on_player_join(c.player); }, false);

void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_SETTINGS || from != 0 || !is_client())
        return;
    Values got = g_state.cur;
    bool sent[kCount], st = false;
    if (!read_msg(r, got, sent, st)) {
        H->log(M, SK_WARN, "settings: a malformed table from the host dropped");
        return;
    }
    g_msgs_in++;
    bool first = !g_have_host;
    int changed_count = 0, last_changed = -1;
    for (int i = 0; i < kCount; i++) { // (every message is the host's whole table)
        bool was = !first && g_host_sent[i];
        int old = was ? g_host.v[i] : g_state.cur.v[i];
        if (sent[i] && got.v[i] != old) {
            H->log(M, SK_INFO, "settings: the host's %s = %d (was %d%s)", kDefs[i].key, got.v[i], old, was ? "" : ", own");
            changed_count++;
            last_changed = i;
        }
        g_host_sent[i] = sent[i];
    }
    if (!first && C.feed && changed_count > 0) {
        if (changed_count == 1) {
            std::string lbl = i18n::setting_label(kDefs[last_changed].key, kDefs[last_changed].label);
            std::string val = i18n::setting_value(value_text(last_changed, got.v[last_changed]));
            C.feed(std::string(i18n::tr("The host set ")) + lbl + ": " + val);
        } else {
            char b[128];
            snprintf(b, sizeof b, i18n::tr("The host updated %d session settings"),
                     changed_count);
            C.feed(b);
        }
    }
    g_host = got;
    g_have_host = true;
    g_host_started = st;
}

// lifecycle-exempt: gated by core.session_state_end (BUG-0770) in session_glue.cpp core_state_end and cb.disconnected
void on_disconnect()
{
    if (g_have_host)
        H->log(M, SK_INFO, "settings: the host's table dropped (own values again)");
    g_have_host = false;
    g_host_started = false;
    for (auto& s : g_host_sent)
        s = false;
}

static int raw(Id id)
{
    if (is_client() && g_have_host && g_host_sent[id])
        return g_host.v[id];
    return g_state.cur.v[id];
}

// BUG-0768 (F3 step 3): the settings wired in this step (kNameTags and every row after it) are read by their modules;
// `coop.fix settings.all off` makes each of them read its built-in default (0.7.11: every mechanic as before, friendly
// fire off), the twin of the step's tests. The rows of steps 1-2 have their own switches (settings.cell_regen, F2's).
static bool g_wired = true;
COOP_FIX("settings.all", "BUG-0768", g_wired,
         "settings: the co-op mechanics of F3 step 3 (name tags, friendly fire, joining, Cell knock-out, Tribe, Civ, Space, "
         "creature mode, ...) follow the host's settings");

int get(Id id)
{
    if (id < 0 || id >= kCount)
        return 0;
    int v = !g_wired && id >= kNameTags ? kDefs[id].def : raw(id);
    if (kDefs[id].off_in_rivals && C.rivals && C.rivals())
        return 0;
    return v;
}

bool suppressed_in_rivals(Id id)
{
    return is_off_in_rivals(id) && C.rivals && C.rivals();
}

bool started()
{
    return g_state.started_for(is_client(), g_host_started, world_key(), g_world_kept_fix,
                               C.holds_world && C.holds_world());
}

bool from_host() { return is_client() && g_have_host; }
bool unreadable() { return !is_client() && g_state.is_unreadable(); }
const Values& defaults() { return g_state.defaults; }
std::string diff() { return diff_text(is_client() && g_have_host ? g_host : g_state.cur, Values()); }

bool is_live(Id id)
{
    if (id < 0 || id >= kCount)
        return false;
    if (!g_rivals_preset_fix && id == kFriendlyFire)
        return false;
    return kDefs[id].scope == Scope::Live;
}

bool set(Id id, int value, bool force, std::string* why)
{
    if (id < 0 || id >= kCount)
        return false;
    int clamped = clamp_value(id, value);
    Refusal rf = can_set(id, !is_client(), started(), g_state.cur.v[id], clamped);
    if (rf == Refusal::None && !is_live(id) && started())
        rf = Refusal::SessionStarted;
    if (rf == Refusal::Guest || (rf != Refusal::None && !force)) {
        if (why)
            *why = refusal_text(rf);
        return false;
    }
    value = clamped;
    int old = g_state.cur.v[id];
    bool should_save = false, should_broadcast = false;
    g_state.record_edit(id, value, g_sticky_preset_fix, should_save, should_broadcast);
    if (should_save)
        save();
    H->log(M, SK_INFO, "settings: %s = %d (was %d)%s%s", kDefs[id].key, value, old, force ? " (forced)" : "",
           g_state.open_world.empty() ? ", for the next world" : "");
    if (should_broadcast)
        broadcast();
    return true;
}

int apply_mode_preset(bool rivals_mode, bool force)
{
    if (is_client())
        return -1;
    if (!g_rivals_preset_fix)
        return 0;
    // BUG-1797 (DESIGN-02): never rewrite Scope::Session preset settings from UI once a world/session has started
    // (console/lab commands pass force=true).
    if (!force && started()) {
        H->log(M, SK_INFO, "settings: refused %s mode preset mid-session (Scope::Session settings are locked)",
               rivals_mode ? "Rivals" : "Together");
        return -2;
    }
    bool should_save = false, should_broadcast = false;
    int changed = g_state.apply_preset(rivals_mode, g_sticky_preset_fix, should_save, should_broadcast);
    if (changed > 0) {
        if (should_save)
            save();
        H->log(M, SK_INFO, "settings: applied %s mode preset (%d settings changed)%s",
               rivals_mode ? "Rivals" : "Together", changed, g_state.open_world.empty() ? ", for new worlds" : "");
        if (should_broadcast)
            broadcast();
    } else {
        H->log(M, SK_INFO, "settings: %s mode preset already matched (0 settings changed)",
               rivals_mode ? "Rivals" : "Together");
    }
    return changed;
}

static void list(SkOut* out)
{
    const char* who = is_host() ? "host" : is_client() ? (g_have_host ? "guest (the host's table)" : "guest (own values: no table from the host)") : "alone";
    SAY("settings: %s, world '%s', started=%d pending=%d in=%u out=%u loaded=%u saved=%u kept_frames=%u unreadable=%u\n",
        who, g_state.open_world.empty() ? "-" : g_state.open_world.c_str(), (int)started(), (int)g_state.pending,
        g_msgs_in, g_msgs_out, g_state.loaded, g_state.saved, g_state.kept_frames, g_state.unreadable_reads);
    for (int i = 0; i < kCount; i++) {
        const Def& d = kDefs[i];
        int v = raw((Id)i), e = get((Id)i);
        SAY("%s=%d %s [%s, default %s%s] %s: %s%s - %s\n", d.key, v, value_text(i, v).c_str(),
            is_live((Id)i) ? "live" : "session", value_text(i, g_state.defaults.v[i]).c_str(),
            v != g_state.defaults.v[i] ? ", changed" : "", d.group, d.label, e != v ? " (off: Rivals mode)" : "",
            d.help);
    }
}

int command(void*, int argc, const char* const* argv, SkOut* out)
{
    std::string sub = argc > 1 ? argv[1] : "";
    if (sub.empty() || sub == "list") {
        list(out);
        return 0;
    }
    if (sub == "get" && argc > 2) {
        int id = find(argv[2]);
        if (id < 0) {
            SAY("no setting '%s'", argv[2]);
            return 1;
        }
        SAY("%s=%d", argv[2], get((Id)id));
        return 0;
    }
    if ((sub == "set" || sub == "force") && argc > 3) {
        int id = find(argv[2]), v = 0;
        if (id < 0) {
            SAY("no setting '%s' (coop.settings lists them)", argv[2]);
            return 1;
        }
        if (!parse_value(id, argv[3], v)) {
            SAY("%s: '%s' is not a value (on, off, default or %d..%d)", argv[2], argv[3], kDefs[id].min, kDefs[id].max);
            return 1;
        }
        std::string why;
        if (!set((Id)id, v, sub == "force", &why)) {
            SAY("refused: %s: %s", kDefs[id].key, why.c_str());
            return 1;
        }
        SAY("%s=%d %s%s", kDefs[id].key, v, value_text(id, v).c_str(),
            g_state.open_world.empty() ? " (for the next world)" : "");
        return 0;
    }
    if (sub == "preset" && argc > 2) {
        std::string pv = argv[2];
        bool riv = false;
        if (pv == "rivals" || pv == "all_rivals")
            riv = true;
        else if (pv == "together" || pv == "all_together")
            riv = false;
        else {
            SAY("unknown preset '%s' (use rivals or together)", argv[2]);
            return 1;
        }
        int n = apply_mode_preset(riv, true);
        if (n < 0) {
            SAY("refused: preset: %s", refusal_text(n == -2 ? Refusal::SessionStarted : Refusal::Guest));
            return 1;
        }
        SAY("preset %s: %d settings changed%s", riv ? "rivals" : "together", n,
            g_state.open_world.empty() ? " (for the next world)" : "");
        return 0;
    }
    if (sub == "stored") { // tests: the stored file of the world open now
        Values v;
        if (g_state.open_world.empty() || load_file(g_state.open_world, v) != FileRead::Ok) {
            SAY("stored: none%s", g_state.open_world.empty() ? " (no world open)" : "");
            return 1;
        }
        SAY("stored '%s': %s", g_state.open_world.c_str(), diff_text(v, Values()).c_str());
        return 0;
    }
    SAY("coop.settings [list] | get <key> | set <key> on|off|default|<n> | preset rivals|together | force <key> <value> "
        "(tests: ignores the scope) | stored");
    return 1;
}

} // namespace settings
