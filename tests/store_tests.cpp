// Native tests for the per-player store on the host's disk (player_store.h, E1 of docs/plan-0.7.15.md, BUG-1149) and
// the kept stores reading it (space_kept.h restore / rekey), the rejoin token's 30 days (rejoin_kept.h, BUG-1150).
// make test (built with AddressSanitizer).
#include <cstdarg>
#include <cstdio>
#include <set>
#include <string>
#include <vector>

#include "autosave.h"
#include "civ_wallet_logic.h"
#include "net/session.h"
#include "owner_claims.h"
#include "player_store.h"
#include "rejoin_kept.h"
#include "rivals_logic.h"
#include "settings_core.h"
#include "share_wait.h"
#include "space_kept.h"
#define SPORECOOP_WORLD_PORTABLE_ONLY
#include "world.h"
#undef SPORECOOP_WORLD_PORTABLE_ONLY
#include "world_rx.h"

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using pstore::Parsed;
using pstore::Store;

static std::vector<uint8_t> bytes(std::initializer_list<int> v)
{
    std::vector<uint8_t> o;
    for (int x : v)
        o.push_back((uint8_t)x);
    return o;
}

static void test_keys()
{
    printf("keys\n");
    const uint64_t salt = 0x1234567890ABCDEFull;
    std::string a = pstore::stable_key(salt, "t:00000000deadbeef"), b = pstore::stable_key(salt, "t:00000000deadbeee");
    CHECK(pstore::key_ok(a) && pstore::key_ok(b) && a != b);
    CHECK(a == pstore::stable_key(salt, "t:00000000deadbeef"));                 // the same player: the same key
    CHECK(a != pstore::stable_key(salt + 1, "t:00000000deadbeef"));             // another host's file: another key
    CHECK(a.find("deadbeef") == std::string::npos);                               // the token's hash is not in it
    CHECK(pstore::stable_key(salt, "n:Bob") != pstore::stable_key(salt, "t:Bob")); // a name is no token
    CHECK(pstore::stable_key(salt, "t:1", true) == "host" && pstore::stable_key(salt, "") == "");
    CHECK(!pstore::key_ok("s:12") && !pstore::key_ok("t:00000000deadbeef") && !pstore::key_ok("s:0123456789abcdeZ"));
    // A 24-character HELLO used to keep all characters before its session suffix.
    net::Peer second;
    second.hello_name = std::string(22, 'x') + "星月";
    second.name = second.hello_name;
    second.assign_unique_name([&](const std::string& n, bool) { return n == second.hello_name; });
    CHECK(second.name == std::string(22, 'x') + " 2");
    Store store;
    store.reset("game3/madas.spo");
    const auto original = pstore::stable_key(salt, "n:" + second.hello_name);
    const auto old = pstore::stable_key(salt, "n:" + second.hello_name + " 2");
    const auto literal = pstore::stable_key(salt, "n:" + second.name);
    for (auto key : {original, old, literal})
        CHECK(store.put(key, "guest", "space.badges", 1, bytes({1}), 100));
    const auto key = pstore::stable_key(salt, second.name_key());
    CHECK(key == old && store.get(key, "space.badges"));
    CHECK(store.put(key, second.name, "space.badges", 1, bytes({2}), 101));
    CHECK(store.get(old, "space.badges")->data == bytes({2}));
    CHECK(store.get(literal, "space.badges")->data == bytes({1}));
    CHECK(store.get(original, "space.badges")->data == bytes({1}));
    second.assign_unique_name([](const std::string&, bool) { return false; });
    CHECK(pstore::stable_key(salt, second.name_key()) == literal);
    // the world of a game key
    CHECK(pstore::world_of_game_key("c:\\users\\x\\appdata\\roaming\\spore\\games\\game3\\madas.spo") == "game3/madas.spo");
    CHECK(pstore::world_of_game_key("C:\\Spore\\Games\\Game0\\Bob's World.spo") == "game0/bob's world.spo");
    CHECK(pstore::world_of_game_key("madas.spo") == "" && pstore::world_of_game_key("") == "");
    CHECK(pstore::world_of_game_key("x\\..\\madas.spo") == "");
}

static void test_round_trip()
{
    printf("round trip\n");
    Store s;
    s.reset("game3/madas.spo");
    s.saved = 1'800'000'000;
    std::string bob = pstore::stable_key(7, "t:1"), eve = pstore::stable_key(7, "t:2");
    CHECK(s.put(bob, "Bob", "space.colonies", 1, bytes({1, 2, 3, 4}), 100));
    CHECK(!s.put(bob, "Bob", "space.colonies", 1, bytes({1, 2, 3, 4}), 100)); // the same: no change
    CHECK(s.put(bob, "Bob", "space.badges", 2, bytes({}), 100));               // an empty record is a record
    CHECK(s.put(eve, "Ева Иванова 100%", "civ.cities", 1, bytes({0xFF, 0, 0x7F}), 200));
    CHECK(s.put("host", "Host", "civ.cities", 1, bytes({9}), 200));
    CHECK(s.put_world("space.rivals", 1, bytes({1, 0, 0, 0})));
    CHECK(!s.put("nobody", "X", "a", 1, {}, 1) && !s.put(bob, "Bob", "Bad Name", 1, {}, 1));
    std::string t = s.text();
    CHECK(t.find("Bob") != std::string::npos && t.find("t:1") == std::string::npos); // names yes, tokens no
    Store r;
    CHECK(r.parse(t, "game3/madas.spo") == Parsed::Ok);
    CHECK(r.saved == s.saved && r.players.size() == 3 && r.records() == 5);
    CHECK(r.get(bob, "space.colonies") && r.get(bob, "space.colonies")->data == bytes({1, 2, 3, 4}));
    CHECK(r.get(bob, "space.badges") && r.get(bob, "space.badges")->ver == 2 && r.get(bob, "space.badges")->data.empty());
    CHECK(r.name_of(eve) == "Ева Иванова 100%" && r.get(eve, "civ.cities")->data == bytes({0xFF, 0, 0x7F}));
    CHECK(r.get_world("space.rivals") && r.get_world("space.rivals")->data == bytes({1, 0, 0, 0}));
    CHECK(r.text() == t);
    // a record of a feature or version this build does not know is kept and written back as it was
    std::string newer = t.substr(0, t.rfind("end ")) + "x-new-line 1 2 3\n";
    newer.insert(newer.find("\np ") + 1, "w future.thing 9 abcd\n");
    newer += "end ";
    char sum[16];
    snprintf(sum, sizeof sum, "%08x\n", pstore::fnv32(newer.substr(0, newer.size() - 4)));
    newer += sum;
    Store f;
    CHECK(f.parse(newer, "game3/madas.spo") == Parsed::Ok && f.get_world("future.thing") &&
          f.get_world("future.thing")->ver == 9);
    CHECK(f.text().find("w future.thing 9 abcd") != std::string::npos);
}

static void test_bad_files()
{
    printf("damaged and foreign files\n");
    Store s;
    s.reset("game3/madas.spo");
    s.put(pstore::stable_key(1, "t:1"), "Bob", "space.colonies", 1, bytes({1}), 1);
    std::string t = s.text();
    Store r;
    CHECK(r.parse("", "game3/madas.spo") == Parsed::Empty && r.players.empty());
    CHECK(r.parse(t, "game4/madas.spo") == Parsed::Foreign && r.players.empty() && r.world == "game4/madas.spo");
    CHECK(r.parse(t.substr(0, t.size() / 2), "game3/madas.spo") == Parsed::Damaged && r.players.empty()); // cut
    std::string changed = t;
    changed[changed.find("Bob")] = 'R'; // one byte changed: the sum no longer matches
    CHECK(r.parse(changed, "game3/madas.spo") == Parsed::Damaged && r.players.empty());
    CHECK(r.parse("garbage\nend 00000000\n", "game3/madas.spo") == Parsed::Damaged);
    std::string other = "sporecoop-store 2\nworld game3/madas.spo\n";
    char sum[24];
    snprintf(sum, sizeof sum, "end %08x\n", pstore::fnv32(other));
    CHECK(r.parse(other + sum, "game3/madas.spo") == Parsed::Damaged); // another format version
    // a record line before any player line, bad hex: damaged
    std::string bad = "sporecoop-store 1\nworld game3/madas.spo\nr space.colonies 1 00\n";
    snprintf(sum, sizeof sum, "end %08x\n", pstore::fnv32(bad));
    CHECK(r.parse(bad + sum, "game3/madas.spo") == Parsed::Damaged);
    std::string badhex = "sporecoop-store 1\nworld game3/madas.spo\nw a 1 0g\n";
    snprintf(sum, sizeof sum, "end %08x\n", pstore::fnv32(badhex));
    CHECK(r.parse(badhex + sum, "game3/madas.spo") == Parsed::Damaged);

    // Exercise the parser past the checksum, including incomplete known rows and future extensions.
    auto parse_row = [&](const std::string& row) {
        std::string body = "sporecoop-store 1\nworld game3/madas.spo\n" + row + "\n";
        snprintf(sum, sizeof sum, "end %08x\n", pstore::fnv32(body));
        return r.parse(body + sum, "game3/madas.spo");
    };
    CHECK(parse_row("w a 4294967297 00") == Parsed::Damaged);
    CHECK(parse_row("p host 3x name") == Parsed::Damaged);
    CHECK(parse_row("p host 30 bad%2x") == Parsed::Damaged);
    CHECK(parse_row("saved 9223372036854775808") == Parsed::Damaged);
    CHECK(parse_row("p host 10 host\np broken\nr progress 1 11") == Parsed::Damaged && r.players.empty());
    CHECK(parse_row("future alpha beta gamma delta extra") == Parsed::Ok);
    CHECK(parse_row("    ") == Parsed::Ok);
}

// BUG-1107 / BUG-1109: another game under the same name finds nothing by its key; the name is a fallback only on the
// host's word (adopt)
static void test_name_fallback()
{
    printf("name fallback\n");
    const uint64_t salt = 99;
    Store s;
    s.reset("game0/a.spo");
    std::string bob = pstore::stable_key(salt, "t:aaaa"), other = pstore::stable_key(salt, "t:bbbb");
    s.put(bob, "Bob", "space.colonies", 1, bytes({1, 2}), 10);
    CHECK(!s.get(other, "space.colonies")); // another game named Bob: nothing
    // its name finds the stored Bob (a second Bob of the session is "Bob 2"), but never itself or the host
    CHECK(s.by_name("Bob", other) == std::vector<std::string>{bob});
    CHECK(s.by_name("Bob 2", other) == std::vector<std::string>{bob});
    CHECK(s.by_name("Bob", bob).empty() && s.by_name("Bobby").empty() && s.by_name("").empty());
    // the host hands them over: the records move, the old key is gone
    CHECK(s.adopt(bob, other, "Bob", 20));
    CHECK(!s.get(bob, "space.colonies") && s.get(other, "space.colonies")->data == bytes({1, 2}));
    CHECK(!s.adopt(bob, other, "Bob", 20) && !s.adopt(other, other, "Bob", 20) && !s.adopt(other, "x", "Bob", 20));
    // both have a record: the handed over one wins
    s.put(bob, "Bob", "space.colonies", 1, bytes({7}), 30);
    s.put(bob, "Bob", "space.badges", 1, bytes({8}), 30);
    CHECK(s.adopt(bob, other, "Bob", 40) && s.get(other, "space.colonies")->data == bytes({7}) &&
          s.get(other, "space.badges")->data == bytes({8}));
}

// Exercise the actual console command with an in-memory session and Rivals save/adopt hooks.
namespace store {
static double g_test_now = 1.0;
static std::string g_out_text;
struct SkOut {};
static struct {
    void out_printf(SkOut*, const char* fmt, ...)
    {
        char buf[512];
        va_list ap;
        va_start(ap, fmt);
        int n = vsnprintf(buf, sizeof buf, fmt, ap);
        va_end(ap);
        if (n > 0)
            g_out_text.append(buf, (size_t)std::min(n, (int)sizeof(buf) - 1));
    }
    void log(int, int, const char*, ...) {}
    double time_seconds() const { return g_test_now; }
} host, *H = &host;
constexpr int M = 0, SK_INFO = 1;
static struct {
    std::vector<net::PlayerInfo> roster;
    const auto& players() { return roster; }
    uint8_t my_id() { return 0; }
} session;
static struct { decltype(session)* sess = &session; } C;
static pstore::StoreHost g_host;
static bool g_unreadable_fix = true;
static uint32_t g_read_error = 0;
static uint32_t g_unreadable_n = 0;
static bool g_fail_profile_lookup = false;
static bool g_fail_disk_read = false;
static bool g_fail_disk_commit = false;
static int g_disk_reads = 0;
static std::map<std::wstring, std::string> g_disk_files;
static std::wstring file_of(const std::string& world, bool, uint32_t* err_out = nullptr)
{
    if (g_fail_profile_lookup) {
        if (err_out)
            *err_out = 0x80004005u; // E_FAIL
        return L"";
    }
    std::string resolved = pstore::resolve_world_path("fixture/Spore/Games-sporecoop-store", world, '/');
    if (resolved.empty()) {
        if (err_out)
            *err_out = 123u; // ERROR_INVALID_NAME
        return L"";
    }
    return std::wstring(resolved.begin(), resolved.end());
}
static pstore::Got read_file(const std::wstring& path, std::string& text)
{
    g_disk_reads++;
    text.clear();
    if (g_fail_disk_read) {
        g_read_error = 32u; // ERROR_SHARING_VIOLATION
        if (g_unreadable_fix)
            g_unreadable_n++;
        return pstore::Got::Unreadable;
    }
    auto it = g_disk_files.find(path);
    if (it == g_disk_files.end())
        return pstore::Got::Missing;
    text = it->second;
    return pstore::Got::Text;
}
static bool g_owner_names_fix = true;
static bool g_save_opened_fix = true;
static bool g_test_is_client = false;
static bool g_test_in_scenario = false;
static unsigned g_adopted;
static unsigned g_cb_opened = 0, g_cb_save = 0, g_cb_adopt = 0, g_cb_collect = 0;
static bool g_use_store_host_write = false;
static int64_t now_unix() { return 50; }
static bool is_host() { return !g_test_is_client; }
static bool is_client() { return g_test_is_client; }
static bool in_scenario_mode() { return g_test_in_scenario; }
static Store* world() { return (g_host.open && !in_scenario_mode()) ? &g_host.cur : nullptr; }
static std::string key_of(uint8_t id)
{
    if (!id)
        return "host";
    return id == 1 ? pstore::stable_key(99, "t:abcd") : pstore::stable_key(99, "t:abcd" + std::to_string(id));
}
static rivals::PersistedWorld saved;
static rivals::Chronicle live;
static std::string disk;
struct Feature {
    const char* name;
    void (*save)(Store&, int64_t);
    void (*adopt)(const std::string&, const std::string&);
    void (*opened)();
    bool (*stage_adopt)(Store&, const std::string&, const std::string&, int64_t) = nullptr;
};
static auto& features()
{
    static std::vector<Feature> hooks{{"rivals.state",
        [](Store& s, int64_t) {
            g_cb_save++;
            s.put_world("rivals.state", 1, saved.encode());
        },
        [](const auto& from, const auto& to) {
            g_cb_adopt++;
            saved.adopt_key(from, to, &live);
        },
        []() { g_cb_opened++; }}};
    return hooks;
}
static void opened_by_save()
{
    if (!g_save_opened_fix || !g_host.open)
        return;
    for (auto& f : features())
        if (f.opened)
            f.opened();
}
static pstore::Got read_world_cb(const std::string& w, std::string& text);
static bool open_world(const std::string& w)
{
    return g_host.open_world(
        w, 1.0, g_unreadable_fix, read_world_cb, [](const std::string&) {}, [](const std::string&) {},
        [](const std::string&, Parsed) {}, [](const std::string&, bool, Parsed) {});
}
static void say_status(SkOut*) {}
static void collect()
{
    g_cb_collect++;
    int64_t now = now_unix();
    for (auto& f : features())
        if (f.save)
            f.save(g_host.cur, now);
}
static bool write_now(bool force, bool sync = false)
{
    if (!g_use_store_host_write)
        return g_host.cur.encode_checked(disk);
    if (!g_host.open || g_host.cur.world.empty())
        return false;
    std::wstring path = file_of(g_host.cur.world, true);
    if (path.empty())
        return false;
    std::string encoded;
    auto prep = g_host.prepare_write(force, g_disk_files.count(path) != 0, now_unix(), encoded);
    if (prep != pstore::StoreHost::WritePrep::Ready)
        return prep == pstore::StoreHost::WritePrep::SkipEmpty;
    if (sync) {
        return g_host.write_sync(encoded, [&](const std::string& w, const std::string& txt) {
            if (g_fail_disk_commit) {
                g_host.write_fails++;
                g_host.last_error = "simulated commit failure";
                return false;
            }
            std::wstring wp = file_of(w, true);
            if (wp.empty())
                return false;
            g_disk_files[wp] = txt;
            g_host.writes++;
            return true;
        });
    }
    g_host.queue_pending(std::move(encoded));
    return true;
}
} // namespace store

#define STORE_ADOPT_ONLY
#include "store.cpp"
#undef STORE_ADOPT_ONLY

static void test_legacy_rivals_adoption()
{
    using namespace store;
    const std::string blob = "cfg 1 1 1 1 1 300 3 1\nchr name:Alice 150\n"
                             "hisk 4 1 name:Alice 150 Galaxy Core\ncore name:Alice 1\n";
    for (uint8_t id : {0, 1}) {
        const auto target = key_of(id);
        g_host.cur.reset("game0/a.spo");
        g_host.open = true;
        g_host.serial = 1;
        disk.clear();
        session.roster = {{0, id ? "Bob" : "Alice", ""}, {1, id ? "Alice" : "Bob", ""}};
        CHECK(saved.decode({blob.begin(), blob.end()}));
        live.history = saved.history;
        saved.adopt_handoff_names({{"Alice", target}}, live);
        CHECK(!saved.chronicle_by_key.count(target) && saved.chronicle_by_key.at("name:Alice") == 150);
        if (id)
            collect(); // The new host can also adopt an imported handoff before its first save.
        CHECK(!pstore::key_ok("name:Alice") && g_host.cur.players.empty());
        const char* argv[] = {"coop.store", "adopt", "Alice"};
        CHECK(adopt_command(3, argv, nullptr, "game0/a.spo") == 0);
        CHECK(saved.chronicle_by_key[target] == 150 && saved.core_finisher_by_key[target] &&
              live.history.at(0).player_key == target);
        Store reopened;
        CHECK(reopened.parse(disk, "game0/a.spo") == Parsed::Ok);
        const auto* rec = reopened.get_world("rivals.state");
        rivals::PersistedWorld reloaded;
        CHECK(rec && reloaded.decode(rec->data) && reloaded.chronicle_by_key[target] == 150 &&
              reloaded.core_finisher_by_key[target] && reloaded.history.at(0).player_key == target &&
              !reloaded.chronicle_by_key.count("name:Alice") && !reloaded.core_finisher_by_key.count("name:Alice"));
        const char* repeat[] = {"coop.store", "adopt", "Bob", "name:Alice"};
        CHECK(adopt_command(4, repeat, nullptr, "game0/a.spo") != 0);
    }

    // A same-name stable player requires the host to specify which source to use.
    const auto previous = pstore::stable_key(99, "t:ffff");
    g_host.cur.put(previous, "Alice", "space.badges", 1, bytes({1}), 0);
    CHECK(saved.decode({blob.begin(), blob.end()}));
    const char* explicit_source[] = {"coop.store", "adopt", "Alice", "name:Alice"};
    CHECK(adopt_command(3, explicit_source, nullptr, "game0/a.spo") != 0 && saved.has_owner("name:Alice"));
    CHECK(adopt_command(4, explicit_source, nullptr, "game0/a.spo") == 0 && !saved.has_owner("name:Alice"));
    CHECK(g_host.cur.get(previous, "space.badges") && !g_host.cur.get(key_of(1), "space.badges"));
    CHECK(adopt_command(3, explicit_source, nullptr, "game0/a.spo") == 0 && g_host.cur.get(key_of(1), "space.badges"));
}

static void test_bounds()
{
    printf("bounds\n");
    Store s;
    s.reset("game0/a.spo");
    s.put("host", "Host", "civ.cities", 1, bytes({1}), 0);
    for (int i = 0; i < 100; i++)
        s.put(pstore::stable_key(5, "t:" + std::to_string(i)), "P" + std::to_string(i), "space.badges", 1, bytes({1}), 1000 + i);
    CHECK(s.players.size() == pstore::kMaxPlayers && s.players.count("host")); // the oldest went, never the host
    CHECK(!s.players.count(pstore::stable_key(5, "t:0")) && s.players.count(pstore::stable_key(5, "t:99")));
    CHECK(!s.put("host", "Host", "big", 1, std::vector<uint8_t>(pstore::kMaxRecordBytes + 1), 0));
    // drop_empty: a player with nothing left is no player
    std::string k = pstore::stable_key(5, "t:99");
    CHECK(s.put(k, "P99", "space.badges", 1, {}, 2000, true) && !s.players.count(k));
    CHECK(s.keys_with("civ.cities") == std::vector<std::string>{"host"});
}

static void test_codec()
{
    printf("codec\n");
    pstore::Out o;
    o.u8(7);
    o.u16(0xBEEF);
    o.u32(0xDEADBEEF);
    o.i32(-5);
    o.f32(1.5f);
    o.str("Ева");
    pstore::In in(o.d);
    CHECK(in.u8() == 7 && in.u16() == 0xBEEF && in.u32() == 0xDEADBEEF && in.i32() == -5 && in.f32() == 1.5f &&
          in.str() == "Ева" && in.end());
    CHECK(in.u8() == 0 && !in.ok); // reading past the end
    std::vector<uint8_t> cut = {5, 'a'};
    pstore::In c(cut);
    CHECK(c.str().empty() && !c.ok);
    CHECK(pstore::esc("a b%c\n") == "a%20b%25c%0A" && pstore::esc("") == "%");
    std::string u;
    CHECK(pstore::unesc("a%20b%25c%0A", u) && u == "a b%c\n" && pstore::unesc("%", u) && u.empty());
    CHECK(!pstore::unesc("a%2", u) && !pstore::unesc("a%zz", u));
}

// the kept stores (space_kept.h) read the disk at world load: the restore goes back at the player's next join
static void test_kept_restore()
{
    printf("kept store from disk\n");
    spacekept::KeptStore<std::vector<uint32_t>> st;
    CHECK(st.world(1)); // the host's game started: its first Space world, the store empty
    std::string bob = pstore::stable_key(3, "t:b");
    CHECK(st.restore(bob, "Bob", {0x100, 0x200}) && st.size() == 1);
    CHECK(!st.find(pstore::stable_key(3, "t:other"))); // another game of the name: nothing (BUG-1109)
    // Bob joins (id 1): its first report is the host's copy: the kept colonies go back
    bool first = false;
    auto& e = st.bind(bob, 1, "Bob", true, &first);
    CHECK(first && e.have && e.value.size() == 2);
    st.begin(e, 10);
    CHECK(!st.keep(e, {}) && e.value.size() == 2); // the host's copy is not taken while the restore runs
    CHECK(st.done(1, 0, false) == &e && st.keep(e, {0x100, 0x200, 0x300}) && e.value.size() == 3);
    // a value of this session is not replaced by a later restore
    CHECK(!st.restore(bob, "Bob", {0x1}) && st.find(bob)->value.size() == 3);
    // the host's word: Bob's things to the game that came with a new token (bound as id 2)
    std::string bob2 = pstore::stable_key(3, "t:b2");
    st.bind(bob2, 2, "Bob", true);
    CHECK(st.rekey(bob, bob2) && !st.find(bob) && st.find(bob2)->value.size() == 3 && st.find(bob2)->id == 2);
    CHECK(!st.rekey(bob, bob2));
    CHECK(st.restored() == 1);
}

static void test_rejoin_slot_damage()
{
    using rejoin::SlotLine;
    SlotLine slot;
    const auto pair = SlotLine::pair_of("host", "guest");
    const auto other = SlotLine::pair_of("elsewhere", "guest");
    const std::string line = SlotLine::text(123, pair);
    CHECK(slot.parse(line) && slot.usable_for(pair, true) && !slot.usable_for(other, true));
    CHECK(slot.parse(line.substr(0, 16) + "\n") && slot.usable_for(other, true)); // legacy writer
    for (size_t end : {16u, 17u, 23u, 32u}) {
        CHECK(!slot.parse(line.substr(0, end)));
        CHECK(!slot.usable_for(other, true));
    }
    for (size_t pos : {3u, 16u, 17u, 31u}) {
        std::string broken = line;
        broken[pos] = '!';
        CHECK(!slot.parse(broken) && !slot.usable_for(other, true));
    }
    CHECK(!slot.parse(SlotLine::text(123, 0)) && !slot.usable_for(other, true));

    // A short overwrite used to leave the previous pair and newline after the new token.
    for (size_t len = 1; len < line.size(); ++len) {
        std::string disk = SlotLine::text(321, other);
        size_t pos = 0;
        CHECK(!SlotLine::replace(line, [&] { disk.resize(pos); return true; }, [&](const std::string& data) {
            disk.replace(0, len, data, 0, len);
            pos = len;
            return false;
        }, [] { return true; }));
        CHECK(!slot.parse(disk));
    }
    auto ok = [] { return true; };
    auto fail = [] { return false; };
    auto write = [](const std::string&) { return true; };
    CHECK(!SlotLine::replace(line, fail, write, ok));
    CHECK(!SlotLine::replace(line, ok, write, fail));
    CHECK(SlotLine::replace(line, ok, write, ok));

    rejoin::KeptFile old;
    old.ensure_salt(5);
    old.put("host", "guest", 123, INT64_MIN);
    rejoin::KeptFile loaded;
    CHECK(loaded.parse(old.text()));
    CHECK(!loaded.find("host", "guest", 1));
    CHECK(loaded.expire(1) && loaded.size() == 0);
}

// BUG-1150: the clean leave's token lasts 30 days with net.rejoin_month (a day without)
static void test_token_month()
{
    printf("rejoin token: 30 days\n");
    using rejoin::KeptFile;
    const int64_t t0 = 1'800'000'000;
    KeptFile f;
    f.ensure_salt(42);
    f.put("10.0.0.2:47820", "Bob", 0x77, t0);
    std::string text = f.text();
    KeptFile day, month;
    CHECK(day.parse(text) && month.parse(text));
    month.ttl = KeptFile::kTtlMonth;
    const int64_t week = t0 + 7 * 24 * 3600;
    CHECK(day.find("10.0.0.2:47820", "Bob", week) == 0);       // off: the next week's join gets a fresh token (FAIL side)
    CHECK(month.find("10.0.0.2:47820", "Bob", week) == 0x77);  // on: the same token, the host's store finds the player
    CHECK(month.find("10.0.0.2:47820", "Bob", t0 + KeptFile::kTtlMonth + 1) == 0);
    CHECK(!month.expire(week) && month.size() == 1 && day.expire(week) && day.size() == 0);
}

// E2 (BUG-0864): the host's autosave clock
static void test_autosave()
{
    printf("autosave clock\n");
    autosave::Clock c;
    c.interval = 600;
    CHECK(c.due(1000) == ""); // not running: no session
    c.start(100);
    CHECK(c.due(699) == "" && c.due(700) == "timer");
    // any save of the game starts the timer again (a share save, the player's own)
    c.saved(650);
    CHECK(c.due(700) == "" && c.due(1249) == "" && c.due(1250) == "timer");
    // a milestone: after the settle delay, before the timer
    c.milestone("a new stage", 800);
    CHECK(c.due(801) == "" && c.due(800 + autosave::kMilestoneDelay) == "a new stage" && c.milestones == 1);
    // the game refuses (an editor): again after kRetry
    c.tried(806, false, "an editor is open");
    CHECK(c.refused == 1 && c.refusal == "an editor is open" && c.due(808) == "" && c.due(806 + autosave::kRetry) == "a new stage");
    // posted: nothing more until its write is seen; the write confirms it and ends the milestone
    c.tried(812, true);
    CHECK(c.due(900) == "" && c.posted == 1);
    c.saved(813);
    CHECK(c.confirmed == 1 && !c.pending && c.due(900) == "" && c.due(813 + 600) == "timer");
    // a posted save whose write never comes is lost after kConfirm, tried again after kRearm
    c.tried(1500, true);
    c.tick(1500 + autosave::kConfirm - 1);
    CHECK(c.lost == 0 && c.due(1520) == "");
    c.tick(1500 + autosave::kConfirm + 1);
    CHECK(c.lost == 1 && c.due(1531 + autosave::kRearm - 1) == "" && c.due(1531 + autosave::kRearm) == "timer");
    // a save older than the milestone does not end it
    c.milestone("a colony founded", 2000);
    c.saved(1999);
    CHECK(c.pending);
    // off: nothing, milestones neither
    autosave::Clock off;
    off.interval = 0;
    off.start(0);
    off.milestone("x", 1);
    CHECK(!off.running() && off.due(10000) == "" && off.milestones == 0);
    c.stop();
    CHECK(c.due(1e9) == "");
    CHECK(autosave::ago_text(-1, false) == "not saved yet" && autosave::ago_text(30, false) == "saved just now" &&
          autosave::ago_text(185, false) == "saved 3 min ago" && autosave::ago_text(7300, false) == "saved 2 h ago");
}

// BUG-1203: "a colony founded" once per colony of a Space world, not after a read that missed one for a moment
static void test_new_colonies()
{
    printf("autosave new colony ids\n");
    autosave::NewIds n;
    CHECK(!n.grew(1, {0x01460035u, 0x00460014u}));               // the first read of the world: what it has
    CHECK(!n.grew(1, {0x01460035u}));                            // a read right after a save misses one
    CHECK(!n.grew(1, {0x01460035u, 0x00460014u}));               // ... it is back: no milestone (the bug: 1 -> 2)
    CHECK(n.grew(1, {0x01460035u, 0x00460014u, 0x0046000Cu}));   // a colony founded
    CHECK(!n.grew(1, {0x01460035u, 0x00460014u, 0x0046000Cu}));  // ... only once
    CHECK(!n.grew(1, {}) && !n.grew(1, {0x0046000Cu}));          // gone and back
    CHECK(!n.grew(2, {0x0046000Cu, 0x02460035u}));               // another Space world: its first read again
    CHECK(n.grew(2, {0x0046000Cu, 0x02460035u, 0x03460035u}));
    CHECK(!n.grew(0, {0x05460035u}) && !n.grew(0, {0x05460035u, 0x06460035u})); // no Space world: never
}

// BUG-1153 / BUG-1154: owners by position across a load
static void test_claims()
{
    printf("owner claims\n");
    using claims::Spot;
    std::vector<Spot> spots{{0, 0, 0, "host", 0}, {10, 0, 0, "s:00000000000000aa", 1}, {20, 0, 0, "s:00000000000000bb", 2}};
    // today's objects: a little moved, in another order, one new, one gone
    std::vector<std::array<float, 3>> objs{{20.5f, 0, 0}, {0.2f, 0, 0}, {100, 0, 0}, {9.0f, 0.5f, 0}};
    auto m = claims::match(objs, spots, 3.0f);
    CHECK(m == (std::vector<int>{2, 0, -1, 1}));
    // two objects near one spot: only the nearer one takes it
    std::vector<std::array<float, 3>> two{{10.4f, 0, 0}, {10.1f, 0, 0}};
    CHECK(claims::match(two, spots, 3.0f) == (std::vector<int>{-1, 1}));
    // nothing within the radius
    CHECK(claims::match({{50, 50, 50}}, spots, 3.0f) == (std::vector<int>{-1}));
    // the record round trip; a bad key or position is no record
    pstore::Out o;
    claims::put_spots(o, spots);
    pstore::In in(o.d);
    std::vector<Spot> back;
    CHECK(claims::get_spots(in, back) && in.end() && back.size() == 3 && back[1].key == "s:00000000000000aa" &&
          back[2].flags == 2 && back[1].x == 10);
    std::vector<Spot> bad{{0, 0, 0, "Bob", 0}};
    pstore::Out ob;
    claims::put_spots(ob, bad);
    pstore::In ib(ob.d);
    CHECK(!claims::get_spots(ib, back));
    // the holder: the present player of the key, else the host holds it for the absent one (never another guest)
    auto present = [](const std::string& k) { return k == "host" ? 0 : k == "s:00000000000000aa" ? 2 : -1; };
    CHECK(claims::holder("s:00000000000000aa", present) == 2 && claims::holder("s:00000000000000bb", present) == 0 &&
          claims::holder("host", present) == 0);
}

// BUG-1424 (NET-12): a salt.txt or world file that cannot be read now is not replaced
static void test_unreadable()
{
    printf("unreadable store files (BUG-1424)\n");
    using pstore::Got;
    using pstore::SaltStep;
    using pstore::WorldStep;
    CHECK(pstore::salt_step(Got::Text, true, true) == SaltStep::Use);
    CHECK(pstore::salt_step(Got::Missing, false, true) == SaltStep::MakeNew);     // the first run of a host
    CHECK(pstore::salt_step(Got::Text, false, true) == SaltStep::MakeNew);        // there, no salt in it (kept as .bad)
    CHECK(pstore::salt_step(Got::Unreadable, false, true) == SaltStep::NoKeys);   // the fix: the old salt stays
    CHECK(pstore::salt_step(Got::Unreadable, false, false) == SaltStep::MakeNew); // 0.7.16: every key changed
    CHECK(pstore::world_step(Got::Text, true) == WorldStep::Parse && pstore::world_step(Got::Missing, true) == WorldStep::Empty);
    CHECK(pstore::world_step(Got::Unreadable, true) == WorldStep::Wait);
    CHECK(pstore::world_step(Got::Unreadable, false) == WorldStep::Empty); // 0.7.16: the next write replaced the world's file
    // what a new salt does to the stored players: the same token, another key (why only a missing file may make one)
    CHECK(pstore::stable_key(0x1111, "t:00000000deadbeef") != pstore::stable_key(0x2222, "t:00000000deadbeef"));
}

// NET-4 (BUG-1500): a player owning things only in a world record keeps its name in the file through a marker record
static void test_owner_markers()
{
    printf("owner markers (BUG-1500)\n");
    const uint64_t salt = 99;
    std::string bob = pstore::stable_key(salt, "t:aaaa"), carol = pstore::stable_key(salt, "t:cccc"),
                fresh = pstore::stable_key(salt, "t:ffff");
    Store s;
    s.reset("game0/t.spo");
    s.put_world("tribe.owners", 1, bytes({9, 9})); // the claims name bob and carol (keys inside the world record)
    // without markers: nobody of the name after a round trip (the 0.7.16.1 failure: "0 stored players")
    Store r;
    CHECK(r.parse(s.text(), "game0/t.spo") == Parsed::Ok && r.by_name("Bob", fresh).empty());
    // with markers: names written, found again after the round trip; the host is never marked
    CHECK(s.mark_owners("tribe.owner", {{bob, "Bob"}, {carol, "Carol"}, {"host", "Alice"}}, 100));
    CHECK(!s.mark_owners("tribe.owner", {{bob, "Bob"}, {carol, "Carol"}}, 100)); // nothing new
    CHECK(r.parse(s.text(), "game0/t.spo") == Parsed::Ok);
    CHECK(r.by_name("Bob", fresh) == std::vector<std::string>{bob} && r.name_of(carol) == "Carol");
    CHECK(r.by_name("Alice", fresh).empty());
    // an absent owner (name "" in the map): the stored name stays
    CHECK(!r.mark_owners("tribe.owner", {{bob, ""}, {carol, "Carol"}}, 200) && r.name_of(bob) == "Bob");
    // a key the claims no longer name loses its marker (and the player goes when it has nothing else)
    CHECK(r.mark_owners("tribe.owner", {{bob, ""}}, 300) && r.name_of(carol).empty() && !r.players.count(carol));
    // another feature's marker is its own
    CHECK(r.mark_owners("civ.owner", {{carol, "Carol"}}, 300) && r.get(bob, "tribe.owner") && r.get(carol, "civ.owner"));
    // adopt moves the marker with the player
    CHECK(r.adopt(bob, fresh, "Bob", 400) && r.get(fresh, "tribe.owner") && !r.get(bob, "tribe.owner"));
}

static void test_checked_limits()
{
    using namespace pstore;
    Store s;
    s.reset("game0/big.spo");
    const std::string k = stable_key(42, "t:aaaa");
    // put_checked distinguishes Invalid, TooLarge, Changed, and Unchanged
    CHECK(s.put_checked("bad", "A", "space.cities", 1, {1}, 10) == Store::PutStatus::Invalid);
    CHECK(s.put_checked(k, "A", "BAD FEATURE", 1, {1}, 10) == Store::PutStatus::Invalid);
    CHECK(s.put_checked(k, "A", "space.cities", 1, std::vector<uint8_t>(kMaxRecordBytes + 1, 7), 10) ==
          Store::PutStatus::TooLarge);
    CHECK(s.put_checked(k, "A", "space.cities", 1, {1, 2, 3}, 10) == Store::PutStatus::Changed);
    CHECK(s.put_checked(k, "A", "space.cities", 1, {1, 2, 3}, 10) == Store::PutStatus::Unchanged);
    // encode_checked accepts <= 8 MiB and rejects > 8 MiB so write_now never produces an unreadable .bad file
    std::string enc;
    CHECK(s.encode_checked(enc) && enc.size() <= kMaxFileBytes);
    Store parsed;
    CHECK(parsed.parse(enc, "game0/big.spo") == Parsed::Ok);

    // Build 17 players each with 256 KiB binary record (512 KiB hex each -> > 8.5 MiB total text)
    std::vector<uint8_t> chunk(kMaxRecordBytes, 0xAB);
    for (int i = 0; i < 17; i++) {
        std::string pk = stable_key(42, "t:player" + std::to_string(i));
        CHECK(s.put_checked(pk, "P" + std::to_string(i), "space.cities", 1, chunk, 100 + i) ==
              Store::PutStatus::Changed);
    }
    CHECK(!s.encode_checked(enc) && enc.size() > kMaxFileBytes);
    CHECK(parsed.parse(enc, "game0/big.spo") == Parsed::Damaged);
}

// BUG-2122: preserve remembered rejoin identity across transient read failures at join
static void test_rejoin_transient_read()
{
    printf("rejoin transient read (BUG-2122)\n");
    using namespace rejoin;

    struct FakeRejoinIo {
        bool slot_open = true;
        uint64_t slot_token = 0;
        uint64_t slot_pair = 0;
        bool file_exists = false;
        std::string file_text;
        std::string bad_backup;
        int fail_reads_remaining = 0;
        bool fail_reads_always = false;
        int read_calls = 0;
        int write_calls = 0;
        uint64_t next_fresh = 1000;
        int64_t now = 1'800'000'000;

        void open_slot() {}
        bool has_slot() const { return slot_open; }
        SlotResult read_slot(uint64_t pair, uint64_t legacy_pair = 0)
        {
            if (!slot_open || !slot_token)
                return {SlotRead::Empty, 0};
            if (!slot_pair || slot_pair == pair || (legacy_pair && slot_pair == legacy_pair))
                return {SlotRead::Ok, slot_token};
            return {SlotRead::Unrelated, 0};
        }
        bool write_slot(uint64_t t, uint64_t pair)
        {
            slot_token = t;
            slot_pair = t ? pair : 0;
            return true;
        }
        uint64_t fresh() { return ++next_fresh; }
        int64_t now_unix() const { return now; }
        DiskRead disk_load(KeptFile& f)
        {
            read_calls++;
            f = KeptFile();
            f.ttl = KeptFile::kTtlMonth;
            if (fail_reads_always || fail_reads_remaining > 0) {
                if (fail_reads_remaining > 0)
                    fail_reads_remaining--;
                return DiskRead::Unreadable;
            }
            if (!file_exists)
                return DiskRead::Missing;
            return f.parse(file_text) ? DiskRead::Ok : DiskRead::Corrupt;
        }
        bool disk_put(const std::string& host, const std::string& name, uint64_t token)
        {
            KeptFile f;
            DiskRead st = disk_load(f);
            if (!disk_put_may_write(st))
                return false;
            if (st == DiskRead::Corrupt)
                bad_backup = file_text;
            f.ensure_salt(fresh());
            f.put(host, name, token, now);
            file_text = f.text();
            file_exists = true;
            write_calls++;
            return true;
        }
        uint64_t disk_peek(const std::string& host, const std::string& name) const
        {
            if (!file_exists)
                return 0;
            KeptFile f;
            f.ttl = KeptFile::kTtlMonth;
            return f.parse(file_text) ? f.find(host, name, now) : 0;
        }
    };

    const std::string host_a = "127.0.0.1:47810";
    const std::string host_b = "127.0.0.2:47810";
    const std::string name = "Guest";

    // 1. Two-process restart + transient first-join read failure + bounded retry recovery
    {
        FakeRejoinIo io;
        io.disk_put(host_a, name, 111);
        io.disk_put(host_b, name, 222);
        CHECK(io.disk_peek(host_a, name) == 111 && io.disk_peek(host_b, name) == 222);

        // Process 2 starts fresh (empty memory, empty slot), first read fails transiently.
        SessionState proc2;
        io.fail_reads_remaining = 1;
        io.read_calls = 0;
        auto r1 = proc2.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r1.unreadable() && !r1.ok() && r1.token == 0 && r1.disk == DiskRead::Unreadable);
        CHECK(io.read_calls == 1); // single read per attempt
        CHECK(io.slot_token == 0 && proc2.cur == 0);

        // PendingJoin schedules a non-blocking retry; before delay it waits without minting anything.
        PendingJoin pj;
        pj.start(host_a, host_a, name, "prof1", 10.0);
        CHECK(pj.poll(10.05, false, name, "prof1") == PendingJoin::Step::Wait);
        CHECK(pj.poll(10.16, false, name, "prof1") == PendingJoin::Step::RetryNow);

        // Retry succeeds: recovers original identity 111!
        auto r2 = proc2.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r2.ok() && r2.token == 111 && r2.source == TokenSource::Disk && r2.disk == DiskRead::Ok);
        pj.cancel();

        // Clean exit preserves both host_a (111) and host_b (222) for Process 3.
        proc2.clear(io, true);
        CHECK(io.disk_peek(host_a, name) == 111 && io.disk_peek(host_b, name) == 222);

        // Process 3 starts fresh and immediately recovers original 111 and untouched 222.
        SessionState proc3;
        auto r3 = proc3.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r3.ok() && r3.token == 111 && r3.source == TokenSource::Disk);
        proc3.clear(io, true);
        CHECK(io.disk_peek(host_a, name) == 111 && io.disk_peek(host_b, name) == 222);
    }

    // 2. Persistent read failure: bounded retries exhaust without minting/replacing identity; disk file stays intact
    {
        FakeRejoinIo io;
        io.disk_put(host_a, name, 111);
        io.disk_put(host_b, name, 222);
        const std::string original_file = io.file_text;
        const int writes_before = io.write_calls;

        SessionState st;
        PendingJoin pj;
        io.fail_reads_always = true;
        auto r0 = st.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r0.unreadable() && st.cur == 0 && io.slot_token == 0);
        pj.start(host_a, host_a, name, "prof1", 1.0);

        double t = 1.0;
        int attempts = 0;
        PendingJoin::Step final_step = PendingJoin::Step::Idle;
        while (pj.active) {
            t += PendingJoin::kRetryDelay + 0.01;
            CHECK(pj.poll(t, false, name, "prof1") == PendingJoin::Step::RetryNow);
            auto rr = st.lookup_join(io, host_a, host_a, host_a, name, false, true);
            CHECK(rr.unreadable() && rr.token == 0);
            attempts++;
            final_step = pj.on_still_unreadable(t);
        }
        CHECK(attempts == PendingJoin::kMaxRetries && final_step == PendingJoin::Step::Exhausted && !pj.active);
        // Even if the user quits after exhaustion, clear(true) must NOT write or replace anything.
        io.fail_reads_always = false;
        st.clear(io, true);
        CHECK(io.write_calls == writes_before && io.file_text == original_file);
        CHECK(io.disk_peek(host_a, name) == 111 && io.disk_peek(host_b, name) == 222);
    }

    // 3. PendingJoin cancels on different host, name, profile, session open, or explicit leave
    {
        PendingJoin pj;
        pj.start(host_a, host_a, "Guest", "prof1", 5.0);
        CHECK(pj.poll(5.2, false, "OtherName", "prof1") == PendingJoin::Step::Cancelled && !pj.active);

        pj.start(host_a, host_a, "Guest", "prof1", 5.0);
        CHECK(pj.poll(5.2, false, "Guest", "prof2") == PendingJoin::Step::Cancelled && !pj.active);

        pj.start(host_a, host_a, "Guest", "prof1", 5.0);
        CHECK(pj.poll(5.2, true, "Guest", "prof1") == PendingJoin::Step::Cancelled && !pj.active);

        pj.start(host_a, host_a, "Guest", "prof1", 5.0);
        CHECK(!pj.matches(host_b, "Guest", "prof1"));
        pj.cancel(); // explicit leave / new host
        CHECK(pj.poll(6.0, false, "Guest", "prof1") == PendingJoin::Step::Idle);
    }

    // 4. Cold first join (missing file -> FreshMissing) and missing entry (readable file -> FreshNoEntry)
    {
        FakeRejoinIo io;
        SessionState st;
        auto cold = st.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(cold.ok() && cold.disk == DiskRead::Missing && cold.source == TokenSource::FreshMissing);
        uint64_t tok_a = cold.token;
        st.clear(io, true);
        CHECK(io.disk_peek(host_a, name) == tok_a);

        // Fresh process joins host_b (file exists and is Ok, but host_b entry is missing)
        SessionState st2;
        io.read_calls = 0;
        auto miss = st2.lookup_join(io, "  " + host_b + "  ", host_b, host_b, name, false, true);
        CHECK(miss.ok() && miss.disk == DiskRead::Ok && miss.source == TokenSource::FreshNoEntry);
        CHECK(io.read_calls == 1); // single consistent read even when raw != trimmed!
        uint64_t tok_b = miss.token;
        CHECK(tok_b != tok_a);
        st2.clear(io, true);
        CHECK(io.disk_peek(host_a, name) == tok_a && io.disk_peek(host_b, name) == tok_b);
    }

    // 5. Legacy spelling search order (canonical -> trimmed -> raw) on ONE consistent file image
    {
        FakeRejoinIo io;
        const std::string raw = "  127.0.0.1  ";
        const std::string trimmed = "127.0.0.1";
        const std::string canon = "127.0.0.1:47810";

        // Only raw spelling present
        io.disk_put(raw, name, 301);
        SessionState s1;
        io.read_calls = 0;
        auto r_raw = s1.lookup_join(io, raw, trimmed, canon, name, false, true);
        CHECK(r_raw.ok() && r_raw.token == 301 && r_raw.source == TokenSource::Disk && io.read_calls == 1);
        s1.clear(io, false);

        // Trimmed wins over raw
        io.disk_put(trimmed, name, 302);
        SessionState s2;
        io.read_calls = 0;
        auto r_trim = s2.lookup_join(io, raw, trimmed, canon, name, false, true);
        CHECK(r_trim.ok() && r_trim.token == 302 && r_trim.source == TokenSource::Disk && io.read_calls == 1);
        s2.clear(io, false);

        // Canonical wins over trimmed and raw
        io.disk_put(canon, name, 303);
        SessionState s3;
        io.read_calls = 0;
        auto r_canon = s3.lookup_join(io, raw, trimmed, canon, name, false, true);
        CHECK(r_canon.ok() && r_canon.token == 303 && r_canon.source == TokenSource::Disk && io.read_calls == 1);
        s3.clear(io, false);
    }

    // 6. Damaged file (Corrupt) does not block join and backs up .bad on clean leave
    {
        FakeRejoinIo io;
        io.file_exists = true;
        io.file_text = "corrupted-header\n";
        SessionState st;
        auto r = st.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r.ok() && r.disk == DiskRead::Corrupt && r.source == TokenSource::FreshCorrupt);
        st.clear(io, true);
        CHECK(io.bad_backup == "corrupted-header\n" && io.disk_peek(host_a, name) == r.token);
    }

    // 7. Exit-only read failure preserves existing exit write guard (BUG-2113)
    {
        FakeRejoinIo io;
        io.disk_put(host_a, name, 111);
        io.disk_put(host_b, name, 222);
        SessionState st;
        auto r = st.lookup_join(io, "127.0.0.3:47810", "127.0.0.3:47810", "127.0.0.3:47810", name, false, true);
        CHECK(r.ok());
        io.fail_reads_remaining = 1; // fail only at exit disk_put
        st.clear(io, true);
        CHECK(io.disk_peek(host_a, name) == 111 && io.disk_peek(host_b, name) == 222 &&
              io.disk_peek("127.0.0.3:47810", name) == 0);
    }

    // 8. Valid crash-recovery slot identity and in-memory session identity succeed even if disk is unreadable
    {
        FakeRejoinIo io;
        io.disk_put(host_a, name, 111);
        // Crash recovery via slot
        io.slot_token = 555;
        io.slot_pair = SlotLine::pair_of(host_a, name);
        io.fail_reads_always = true;
        SessionState s_crash;
        io.read_calls = 0;
        auto rc = s_crash.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(rc.ok() && rc.token == 555 && rc.source == TokenSource::Slot && io.read_calls == 0);

        // In-memory kept identity from earlier clean leave in same process
        io.slot_token = 0;
        io.slot_pair = 0;
        SessionState s_mem;
        s_mem.kept.push_back({host_a, name, 777});
        io.read_calls = 0;
        auto rm = s_mem.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(rm.ok() && rm.token == 777 && rm.source == TokenSource::Memory && io.read_calls == 0);
    }
}

// BUG-2127 (B1): bind per-player store to verified full normalized slot before import/save
static void test_slot_binding_bug2127()
{
    printf("slot binding before import (BUG-2127)\n");
    using namespace pstore;

    // Fast normalized slot helper and string_view world_of_game_key
    CHECK(is_normalized_slot("game3/example.spo"));
    CHECK(!is_normalized_slot("Game3/example.spo") && !is_normalized_slot("game3\\example.spo"));
    CHECK(!is_normalized_slot("example.spo") && !is_normalized_slot("game3/../example.spo") && !is_normalized_slot(""));
    CHECK(world_of_game_key("game3/example.spo") == "game3/example.spo");
    CHECK(world_of_game_key("C:\\Spore\\Games\\Game4\\Example.spo") == "game4/example.spo");

    struct FakeDisk {
        std::map<std::string, std::string> files;
        std::set<std::string> unreadable;
        int read_calls = 0;
        int write_calls = 0;
        int bad_moves = 0;

        Got read(const std::string& w, std::string& out)
        {
            read_calls++;
            out.clear();
            if (unreadable.count(w))
                return Got::Unreadable;
            auto it = files.find(w);
            if (it == files.end())
                return Got::Missing;
            out = it->second;
            return Got::Text;
        }
        void write(const std::string& w, const std::string& text)
        {
            files[w] = text;
            write_calls++;
        }
    };

    struct U32Backend {
        const char* feature = "space.colonies";
        uint16_t ver = 1;
        uint32_t serial = 0;
        uint32_t read = 0, skipped = 0, written = 0;
        std::string world;
        uint32_t epoch = 0;
        std::vector<uint8_t> encode(const std::vector<uint32_t>& v) const
        {
            Out o;
            for (uint32_t p : v)
                o.u32(p);
            return o.d;
        }
        bool decode(const std::vector<uint8_t>& d, std::vector<uint32_t>& v) const
        {
            if (d.size() % 4)
                return false;
            In in(d);
            v.clear();
            while (in.ok && in.p < d.size())
                v.push_back(in.u32());
            return in.end();
        }
    };

    const std::string key = stable_key(77, "t:guest1");
    const std::string slot_a = "game3/example.spo";
    const std::string slot_b = "game4/example.spo";

    auto seed_slot = [&](FakeDisk& disk, const std::string& slot, uint32_t planet) {
        Store s;
        s.reset(slot);
        Out o;
        o.u32(planet);
        s.put(key, "Guest", "space.colonies", 1, o.d, 100);
        disk.files[slot] = s.text();
    };
    auto read_planet = [&](const FakeDisk& disk, const std::string& slot) -> uint32_t {
        auto it = disk.files.find(slot);
        if (it == disk.files.end())
            return 0;
        Store s;
        if (s.parse(it->second, slot) != Parsed::Ok)
            return 0;
        const Record* r = s.get(key, "space.colonies");
        if (!r || r->data.size() != 4)
            return 0;
        In in(r->data);
        return in.u32();
    };

    // 1. A/111 vs B/222 at 0.2 s AND 1.2 s, same planet name "example.spo", no menu observed
    for (double delay : {0.2, 1.2}) {
        FakeDisk disk;
        seed_slot(disk, slot_a, 111u);
        seed_slot(disk, slot_b, 222u);

        StoreHost host;
        spacekept::KeptStore<std::vector<uint32_t>> kept;
        U32Backend backend;

        auto do_tick = [&](const std::string& resolved, const std::string& pname, uint32_t ep, double t) {
            auto act = host.tick(
                resolved, pname, false, false, t, true,
                [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                [](const std::string&) {}, [](const std::string&) {},
                [&](const std::string&, Parsed) { disk.bad_moves++; },
                [](const std::string&, bool, Parsed) {});
            bool emptied = kept.world(ep);
            auto out = spacekept::disk_sync_from(backend, kept, host.open ? &host.cur : nullptr, host.serial, emptied,
                                                 true, ep);
            return std::make_pair(act, out);
        };
        bool write_ok = true;
        auto do_save = [&](const std::string& resolved, const std::string& pname, uint32_t ep, double t) {
            return host.after_save(
                resolved, pname, false, false, t, true,
                [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                [](const std::string&) {}, [](const std::string&) {},
                [&](const std::string&, Parsed) { disk.bad_moves++; },
                [](const std::string&, bool, Parsed) {},
                [&]() {
                    bool emptied = kept.world(ep);
                    spacekept::disk_sync_from(backend, kept, host.open ? &host.cur : nullptr, host.serial, emptied, true,
                                              ep);
                },
                [&]() {
                    spacekept::disk_save_to(backend, kept, host.cur, host.open ? &host.cur : nullptr, host.serial, 200,
                                            true);
                },
                [&]() {
                    std::string enc;
                    if (host.prepare_write(false, disk.files.count(host.cur.world) != 0, 200, enc) ==
                        StoreHost::WritePrep::Ready) {
                        return host.write_sync(enc, [&](const std::string& w, const std::string& text) {
                            if (!write_ok)
                                return false;
                            disk.write(w, text);
                            host.writes++;
                            return true;
                        });
                    }
                    return true;
                });
        };

        // Open slot A at t=10.0
        auto [a0, o0] = do_tick("C:\\Spore\\Games\\Game3\\Example.spo", "example.spo", 1u, 10.0);
        CHECK(a0 == StoreHost::TickAction::Opened && o0 == spacekept::SyncOutcome::ReloadedNewEpoch);
        CHECK(host.cur.world == slot_a && kept.find(key) && kept.find(key)->value == std::vector<uint32_t>{111u});

        // Steady-state fast path on slot A (0 disk reads!)
        int reads_before_fast = disk.read_calls;
        auto [af, of] = do_tick(slot_a, "example.spo", 1u, 10.1);
        CHECK(af == StoreHost::TickAction::FastUnchanged && of == spacekept::SyncOutcome::Skipped);
        CHECK(disk.read_calls == reads_before_fast);

        // Rapid switch to slot B at 10.0 + delay with SAME planet name and NO menu!
        auto [a1, o1] = do_tick(slot_b, "example.spo", 2u, 10.0 + delay);
        CHECK(a1 == StoreHost::TickAction::Opened && o1 == spacekept::SyncOutcome::ReloadedNewEpoch);
        CHECK(host.cur.world == slot_b && backend.world == slot_b);
        CHECK(kept.find(key) && kept.find(key)->value == std::vector<uint32_t>{222u});

        // Two saves on slot B + independent reloads of both slot A and slot B
        CHECK(do_save(slot_b, "example.spo", 2u, 12.5));
        CHECK(do_save(slot_b, "example.spo", 2u, 13.0));
        CHECK(read_planet(disk, slot_b) == 222u && read_planet(disk, slot_a) == 111u);

        // Reload slot A and save twice -> still 111, slot B still 222
        auto [a2, o2] = do_tick(slot_a, "example.spo", 3u, 14.0);
        CHECK(a2 == StoreHost::TickAction::Opened && kept.find(key)->value == std::vector<uint32_t>{111u});
        CHECK(do_save(slot_a, "example.spo", 3u, 14.5));
        CHECK(do_save(slot_a, "example.spo", 3u, 15.0));
        CHECK(read_planet(disk, slot_a) == 111u && read_planet(disk, slot_b) == 222u);

        // A failed replace must leave the last committed snapshot in memory and on disk.
        std::string before, after;
        CHECK(host.cur.encode_checked(before));
        host.queue_pending(before);
        kept.find(key)->value = {333u};
        write_ok = false;
        CHECK(!do_save(slot_a, "example.spo", 3u, 16.0));
        CHECK(!host.pending.active && read_planet(disk, slot_a) == 111u);
        CHECK(host.cur.encode_checked(after) && after == before);
        write_ok = true;
        CHECK(do_save(slot_a, "example.spo", 3u, 17.0));
        CHECK(read_planet(disk, slot_a) == 333u && read_planet(disk, slot_b) == 222u);
    }

    // 2. Real slot switch WITHOUT epoch advance (reused anchor, emptied == false): SwitchedSlot clears old 111!
    {
        FakeDisk disk;
        seed_slot(disk, slot_a, 111u);
        seed_slot(disk, slot_b, 222u);
        StoreHost host;
        spacekept::KeptStore<std::vector<uint32_t>> kept;
        U32Backend backend;
        host.tick(slot_a, "example.spo", false, false, 1.0, true,
                  [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                  [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                  [](const std::string&, bool, Parsed) {});
        kept.world(1u);
        CHECK(spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, true, true, 1u) ==
              spacekept::SyncOutcome::ReloadedNewEpoch);
        CHECK(kept.find(key)->value == std::vector<uint32_t>{111u});

        // Switch to slot B at t=1.2 with SAME epoch (emptied == false!)
        host.tick(slot_b, "example.spo", false, false, 1.2, true,
                  [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                  [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                  [](const std::string&, bool, Parsed) {});
        auto out = spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, false, true, 1u);
        CHECK(out == spacekept::SyncOutcome::SwitchedSlot);
        CHECK(backend.world == slot_b && kept.find(key)->value == std::vector<uint32_t>{222u});
    }

    // 3. BUG-2111: same slot, new epoch, unchanged open serial -> re-imports cleanly and survives two saves
    {
        FakeDisk disk;
        seed_slot(disk, slot_a, 111u);
        StoreHost host;
        spacekept::KeptStore<std::vector<uint32_t>> kept;
        U32Backend backend;
        host.tick(slot_a, "example.spo", false, false, 1.0, true,
                  [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                  [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                  [](const std::string&, bool, Parsed) {});
        uint32_t ser = host.serial;
        kept.world(1u);
        spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, true, true, 1u);
        CHECK(kept.find(key)->value == std::vector<uint32_t>{111u});

        // Reload same slot: store stays open with UNCHANGED serial, world_epoch moves 1 -> 2
        CHECK(host.tick(slot_a, "example.spo", false, false, 1.2, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                        [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::FastUnchanged);
        CHECK(host.serial == ser);
        bool emptied = kept.world(2u);
        CHECK(emptied && kept.entries().empty());
        auto out = spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, emptied, true, 2u);
        CHECK(out == spacekept::SyncOutcome::ReloadedNewEpoch && kept.find(key)->value == std::vector<uint32_t>{111u});
        CHECK(spacekept::disk_save_to(backend, kept, host.cur, &host.cur, host.serial, 300, true));
        CHECK(spacekept::disk_save_to(backend, kept, host.cur, &host.cur, host.serial, 301, true));
        std::string enc;
        CHECK(host.prepare_write(false, true, 301, enc) == StoreHost::WritePrep::Ready);
        disk.write(slot_a, enc);
        CHECK(read_planet(disk, slot_a) == 111u);
    }

    // 4. First binding of unresolved snapshot (no path yet -> after_save) + same-slot reopen preserving session data
    {
        FakeDisk disk;
        StoreHost host;
        spacekept::KeptStore<std::vector<uint32_t>> kept;
        U32Backend backend;
        kept.world(1u);
        // No path yet (snapshot.spo): store stays closed, writes/imports held
        CHECK(host.tick("", "snapshot.spo", false, false, 1.0, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                        [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::UnresolvedClosed);
        CHECK(!host.open);
        std::string enc;
        CHECK(host.prepare_write(true, false, 100, enc) == StoreHost::WritePrep::NotOpen);
        // Guest earns colony 333 before the world has a slot name
        kept.put(key, {333u});
        // First save names the world game3/fresh.spo -> opens, binds unresolved preserving 333, writes synchronously!
        const std::string fresh = "game3/fresh.spo";
        bool sync_wrote = false;
        CHECK(host.after_save(
            fresh, "fresh.spo", false, false, 2.0, true,
            [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
            [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
            [](const std::string&, bool, Parsed) {},
            [&]() {
                auto out = spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, false, true, 1u);
                CHECK(out == spacekept::SyncOutcome::BoundUnresolved);
            },
            [&]() { spacekept::disk_save_to(backend, kept, host.cur, &host.cur, host.serial, 200, true); },
            [&]() {
                std::string e;
                CHECK(host.prepare_write(false, false, 200, e) == StoreHost::WritePrep::Ready);
                disk.write(host.cur.world, e);
                sync_wrote = true;
                return true;
            }));
        CHECK(sync_wrote && read_planet(disk, fresh) == 333u);

        // Same-slot reopen (coop.store reload): valid live session data {333, 444} is preserved!
        kept.put(key, {333u, 444u});
        CHECK(host.open_world(fresh, 3.0, true,
                              [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                              [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                              [](const std::string&, bool, Parsed) {}));
        auto re = spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, false, true, 1u);
        CHECK(re == spacekept::SyncOutcome::ReopenedSameSlot);
        CHECK(kept.find(key)->value == (std::vector<uint32_t>{333u, 444u}));
    }

    // 5. Menu return, no-path transition closing prior slot, read failure recovery, and deferred write cancellation
    {
        FakeDisk disk;
        seed_slot(disk, slot_a, 111u);
        seed_slot(disk, slot_b, 222u);
        StoreHost host;
        spacekept::KeptStore<std::vector<uint32_t>> kept;
        U32Backend backend;

        // Open slot A and queue a deferred write tagged (slot A, serial=1, epoch=1)
        host.tick(slot_a, "example.spo", false, false, 1.0, true,
                  [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                  [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                  [](const std::string&, bool, Parsed) {});
        kept.world(1u);
        spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, true, true, 1u);
        std::string qenc;
        CHECK(host.prepare_write(true, true, 105, qenc) == StoreHost::WritePrep::Ready);
        CHECK(host.queue_pending(qenc, 1u) && host.pending.active && host.pending.world == slot_a);

        // Epoch mismatch blocks deferred write even on same slot
        StoreHost::PendingWrite taken;
        CHECK(!host.take_pending_checked(taken, 2u) && host.stale_writes_dropped == 1u);

        // Queue again, then switch to slot B while slot B is transiently unreadable!
        CHECK(host.queue_pending(qenc, 1u));
        disk.unreadable.insert(slot_b);
        int warn_n = 0, recov_n = 0;
        auto act_unr = host.tick(
            slot_b, "example.spo", false, false, 1.2, true,
            [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
            [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
            [](const std::string&, Parsed) {}, [](const std::string&, bool, Parsed) {});
        CHECK(act_unr == StoreHost::TickAction::WaitingUnreadable && !host.open && host.is_unreadable());
        CHECK(!host.pending.active && warn_n == 1); // old slot A deferred write cancelled!
        // Within 1.0 s retry throttle, tick does NOT spam disk reads
        int reads_during_wait = disk.read_calls;
        CHECK(host.tick(slot_b, "example.spo", false, false, 1.5, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
                        [](const std::string&, Parsed) {}, [](const std::string&, bool, Parsed) {}) ==
              StoreHost::TickAction::WaitingUnreadable);
        CHECK(disk.read_calls == reads_during_wait);
        // after_save while unreadable must NOT collect or overwrite slot B!
        int writes_before = disk.write_calls;
        CHECK(!host.after_save(
            slot_b, "example.spo", false, false, 1.6, true,
            [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
            [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
            [](const std::string&, Parsed) {}, [](const std::string&, bool, Parsed) {},
            []() { CHECK(false); }, []() { CHECK(false); }, []() { CHECK(false); return false; }));
        CHECK(disk.write_calls == writes_before && read_planet(disk, slot_b) == 222u);

        // File recovers: 1.6 + 1.0 = 2.6 s retry throttle, so at 2.7 s slot B opens cleanly and SwitchedSlot loads 222!
        disk.unreadable.erase(slot_b);
        CHECK(host.tick(slot_b, "example.spo", false, false, 2.7, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
                        [](const std::string&, Parsed) {}, [](const std::string&, bool, Parsed) {}) ==
              StoreHost::TickAction::Opened);
        CHECK(recov_n == 1 && host.open && host.cur.world == slot_b && !host.is_unreadable());
        CHECK(spacekept::disk_sync_from(backend, kept, &host.cur, host.serial, false, true, 1u) ==
              spacekept::SyncOutcome::SwitchedSlot);
        CHECK(kept.find(key)->value == std::vector<uint32_t>{222u});

        // Menu return closes store cleanly
        CHECK(host.tick("", "SaveGame", false, false, 3.0, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                        [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::Closed);
        CHECK(!host.open && host.cur.world.empty());

        // Reopen slot A then lose path (unresolved snapshot): closes slot A immediately
        host.tick(slot_a, "example.spo", false, false, 4.0, true,
                  [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                  [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                  [](const std::string&, bool, Parsed) {});
        CHECK(host.open && host.cur.world == slot_a);
        CHECK(host.tick("", "snapshot.spo", false, false, 4.1, true,
                        [&](const std::string& w, std::string& txt) { return disk.read(w, txt); },
                        [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                        [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::UnresolvedClosed);
        CHECK(!host.open && host.cur.world.empty());
    }
}

// BUG-2123 (B2): 256 KiB record & 8 MiB file boundaries, rollback of incoherent in-memory snapshot,
// rate-limited refusal notices, and recovery on a later valid save.
static void test_atomic_limits_and_recovery_bug2123()
{
    printf("atomic store boundaries and recovery (BUG-2123)\n");
    using namespace pstore;

    // 1. Exact 256 KiB single-record boundary through put_checked: below, at, above
    {
        Store s;
        s.reset("game0/lim.spo");
        const std::string k = stable_key(11, "t:lim");
        CHECK(s.put_checked(k, "A", "space.cities", 1, std::vector<uint8_t>(kMaxRecordBytes - 1, 0x11), 10) ==
              Store::PutStatus::Changed);
        CHECK(s.put_checked(k, "A", "space.cities", 1, std::vector<uint8_t>(kMaxRecordBytes, 0x22), 11) ==
              Store::PutStatus::Changed);
        CHECK(s.get(k, "space.cities")->data.size() == kMaxRecordBytes);
        CHECK(s.put_checked(k, "A", "space.cities", 1, std::vector<uint8_t>(kMaxRecordBytes + 1, 0x33), 12) ==
              Store::PutStatus::TooLarge);
        // Refused record left previous valid 256 KiB record untouched
        CHECK(s.get(k, "space.cities")->data.size() == kMaxRecordBytes && s.get(k, "space.cities")->data[0] == 0x22);
    }

    // 2. 8 MiB file boundary (including hex + header + checksum overhead) via StoreHost::after_save:
    // below, exact-fit, above (rollback + keep previous readable file), rate-limited notice, later valid save!
    {
        const std::string slot = "game1/big8m.spo";
        std::string disk_text;
        StoreHost host;
        NoticeLimiter limiter;
        limiter.interval = 30.0;

        auto run_save = [&](double now, auto&& mutate_fn) -> bool {
            return host.after_save(
                slot, "big8m.spo", false, false, now, true,
                [&](const std::string&, std::string& out) {
                    if (disk_text.empty())
                        return Got::Missing;
                    out = disk_text;
                    return Got::Text;
                },
                [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                [](const std::string&, bool, Parsed) {}, []() {},
                [&]() { mutate_fn(host.cur); },
                [&]() -> bool {
                    std::string enc;
                    auto prep = host.prepare_write(false, !disk_text.empty(), (int64_t)now, enc);
                    if (prep == StoreHost::WritePrep::TooLarge) {
                        limiter.allow(now, slot + ":file_limit");
                        return false;
                    }
                    if (prep == StoreHost::WritePrep::Ready) {
                        disk_text = std::move(enc);
                        host.writes++;
                    }
                    return true;
                });
        };

        // Fill 15 players x 256 KiB (each 512 KiB hex -> ~7.68 MiB), then tune player 16 to land just below / at / above 8 MiB
        const std::vector<uint8_t> full_chunk(kMaxRecordBytes, 0xAA);
        CHECK(run_save(10.0, [&](Store& s) {
            for (int i = 0; i < 15; i++)
                CHECK(s.put_checked(stable_key(9, "t:p" + std::to_string(i)), "P" + std::to_string(i),
                                    "space.cities", 1, full_chunk, 10) == Store::PutStatus::Changed);
        }));
        CHECK(!disk_text.empty() && disk_text.size() < kMaxFileBytes);

        // Compute exact remaining hex budget for a 16th player's record to hit kMaxFileBytes (or kMaxFileBytes - 1)
        const std::string k16 = stable_key(9, "t:p15");
        Store probe = host.cur;
        probe.saved = 20;
        probe.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(1, 0xBB), 20);
        size_t base_with_1b = probe.text().size();
        CHECK(base_with_1b < kMaxFileBytes);
        size_t extra_bytes = (kMaxFileBytes - base_with_1b) / 2;
        size_t exact_rec_bytes = 1 + extra_bytes;
        CHECK(exact_rec_bytes <= kMaxRecordBytes);

        // Just below / exact at 8 MiB boundary -> succeeds and parses Ok
        CHECK(run_save(20.0, [&](Store& s) {
            CHECK(s.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(exact_rec_bytes, 0xBB), 20) ==
                  Store::PutStatus::Changed);
        }));
        CHECK(disk_text.size() <= kMaxFileBytes && disk_text.size() >= kMaxFileBytes - 1);
        Store parsed;
        CHECK(parsed.parse(disk_text, slot) == Parsed::Ok);
        const std::string good_disk_before = disk_text;

        // Just above 8 MiB boundary (+1 byte -> +2 hex chars > kMaxFileBytes): refused!
        // Previous readable file stays intact AND in-memory host.cur rolls back to exact_rec_bytes!
        CHECK(!run_save(25.0, [&](Store& s) {
            CHECK(s.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(exact_rec_bytes + 1, 0xCC), 25) ==
                  Store::PutStatus::Changed);
        }));
        CHECK(disk_text == good_disk_before);
        CHECK(parsed.parse(disk_text, slot) == Parsed::Ok);
        CHECK(host.cur.get(k16, "space.cities")->data.size() == exact_rec_bytes);
        CHECK(host.cur.get(k16, "space.cities")->data[0] == 0xBB);
        CHECK(host.write_fails == 1u && limiter.shown == 1u && limiter.suppressed == 0u);

        // Repeated refusal within 30 s is rate-limited (suppressed), after 30 s shown again
        CHECK(!run_save(30.0, [&](Store& s) {
            s.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(exact_rec_bytes + 1, 0xDD), 30);
        }));
        CHECK(limiter.shown == 1u && limiter.suppressed == 1u && disk_text == good_disk_before);
        CHECK(!run_save(60.0, [&](Store& s) {
            s.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(exact_rec_bytes + 1, 0xEE), 60);
        }));
        CHECK(limiter.shown == 2u && limiter.suppressed == 1u && disk_text == good_disk_before);

        // Recovery after refusal: shrinking back within limit allows the later valid save to succeed!
        CHECK(run_save(65.0, [&](Store& s) {
            CHECK(s.put_checked(k16, "P15", "space.cities", 1, std::vector<uint8_t>(1024, 0x77), 65) ==
                  Store::PutStatus::Changed);
        }));
        CHECK(disk_text != good_disk_before && disk_text.size() <= kMaxFileBytes);
        CHECK(parsed.parse(disk_text, slot) == Parsed::Ok);
        CHECK(parsed.get(k16, "space.cities")->data.size() == 1024u &&
              parsed.get(k16, "space.cities")->data[0] == 0x77);
    }
}

// BUG-2215: a temporary profile folder lookup failure must never cache an empty bind or overwrite an existing store.
static void test_profile_lookup_failure_bug2215()
{
    printf("profile folder lookup failure (BUG-2215)\n");
    using namespace pstore;

    // Path resolution helper differentiates unavailable profile root and malformed world keys from valid paths.
    CHECK(resolve_world_path("", "game1/alpha.spo").empty());
    CHECK(resolve_world_path("root", "").empty());
    CHECK(resolve_world_path("root", "alpha.spo").empty());
    CHECK(resolve_world_path("root", "/alpha.spo").empty());
    CHECK(resolve_world_path("root", "game1/").empty());
    CHECK(resolve_world_path("root", "game1/sub/alpha.spo").empty());
    CHECK(resolve_world_path("root", "game1/alpha.spo", '/') == "root/game1/alpha.spo.txt");

    // read_resolved_world never calls read_path_fn on an empty path and returns Got::Unreadable.
    {
        int calls = 0;
        std::string txt = "stale";
        Got g = read_resolved_world(std::string{}, txt, [&](const std::string&, std::string&) {
            calls++;
            return Got::Missing;
        });
        CHECK(g == Got::Unreadable && calls == 0 && txt.empty());
    }

    const std::string world = "game1/alpha.spo";
    const std::string offline_key = "s:0000000000000001";

    auto reset_env = [&]() {
        store::g_unreadable_fix = true;
        store::g_read_error = 0;
        store::g_unreadable_n = 0;
        store::g_fail_profile_lookup = false;
        store::g_fail_disk_read = false;
        store::g_disk_reads = 0;
        store::g_disk_files.clear();
    };
    auto seed_world = [&](const std::string& w) {
        Store initial;
        initial.reset(w);
        CHECK(initial.put(offline_key, "offline", "progress", 1, {42}, 7));
        std::wstring path = store::file_of(w, false);
        CHECK(!path.empty());
        store::g_disk_files[path] = initial.text();
        return path;
    };
    auto write_disk = [&](StoreHost& h) -> bool {
        std::wstring path = store::file_of(h.cur.world, true);
        if (path.empty())
            return false;
        std::string encoded;
        auto prep = h.prepare_write(false, store::g_disk_files.count(path) != 0, 8, encoded);
        if (prep != StoreHost::WritePrep::Ready)
            return prep == StoreHost::WritePrep::SkipEmpty;
        return h.write_sync(encoded, [&](const std::string&, const std::string& txt) {
            store::g_disk_files[path] = txt;
            h.writes++;
            return true;
        });
    };

    // 1. Transient profile lookup failure -> stays closed, retries after recovery, preserves offline record.
    {
        reset_env();
        std::wstring path = seed_world(world);
        StoreHost h;
        int warn_n = 0, recov_n = 0, open_n = 0;
        store::g_fail_profile_lookup = true;

        auto act1 = h.tick(world, "alpha", false, false, 1.0, true, store::read_world_cb,
                           [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
                           [](const std::string&, Parsed) {}, [&](const std::string&, bool, Parsed) { open_n++; });
        CHECK(act1 == StoreHost::TickAction::WaitingUnreadable);
        CHECK(!h.open && h.is_unreadable() && h.serial == 0 && store::g_disk_reads == 0);
        CHECK(warn_n == 1 && recov_n == 0 && open_n == 0 && store::g_read_error == 0x80004005u &&
              store::g_unreadable_n == 1u);

        // Save while profile lookup is still unavailable must NOT open empty, collect, or overwrite.
        CHECK(!h.after_save(world, "alpha", false, false, 1.5, true, store::read_world_cb,
                            [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
                            [](const std::string&, Parsed) {}, [&](const std::string&, bool, Parsed) { open_n++; },
                            []() { CHECK(false); }, []() { CHECK(false); }, [&]() { CHECK(false); return false; }));
        CHECK(!h.open && store::g_disk_reads == 0);

        // Restore profile folder availability: retry after backoff reads existing offline record and preserves it.
        store::g_fail_profile_lookup = false;
        auto act2 = h.tick(world, "alpha", false, false, 3.0, true, store::read_world_cb,
                           [&](const std::string&) { warn_n++; }, [&](const std::string&) { recov_n++; },
                           [](const std::string&, Parsed) {}, [&](const std::string&, bool, Parsed) { open_n++; });
        CHECK(act2 == StoreHost::TickAction::Opened && h.open && !h.is_unreadable());
        CHECK(recov_n == 1 && open_n == 1 && store::g_disk_reads == 1);

        CHECK(h.after_save(world, "alpha", false, false, 4.0, true, store::read_world_cb,
                           [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                           [](const std::string&, bool, Parsed) {}, []() {},
                           [&]() { h.cur.put_world("tribe.owners", 1, {7}); }, [&]() { return write_disk(h); }));
        Store loaded;
        CHECK(loaded.parse(store::g_disk_files[path], world) == Parsed::Ok);
        CHECK(loaded.get_world("tribe.owners") != nullptr);
        CHECK(loaded.get(offline_key, "progress") != nullptr &&
              loaded.get(offline_key, "progress")->data == bytes({42}));
    }

    // 2. Profile lookup recovers right before after_save (before tick backoff expires): save opens & preserves offline row.
    {
        reset_env();
        std::wstring path = seed_world(world);
        StoreHost h;
        int opened_by_save_cb = 0;
        store::g_fail_profile_lookup = true;
        CHECK(h.tick(world, "alpha", false, false, 1.0, true, store::read_world_cb,
                     [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                     [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::WaitingUnreadable);
        CHECK(!h.open);
        store::g_fail_profile_lookup = false;
        CHECK(h.after_save(world, "alpha", false, false, 1.4, true, store::read_world_cb,
                           [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                           [](const std::string&, bool, Parsed) {}, [&]() { opened_by_save_cb++; },
                           [&]() { h.cur.put_world("tribe.owners", 1, {9}); }, [&]() { return write_disk(h); }));
        CHECK(opened_by_save_cb == 1 && h.open && store::g_disk_reads == 1);
        Store loaded;
        CHECK(loaded.parse(store::g_disk_files[path], world) == Parsed::Ok);
        CHECK(loaded.get_world("tribe.owners") != nullptr && loaded.get(offline_key, "progress") != nullptr);
    }

    // 3. Adjacent controls: normal open and temporary file read error both preserve offline record.
    for (bool file_err : {false, true}) {
        reset_env();
        std::wstring path = seed_world(world);
        StoreHost h;
        store::g_fail_disk_read = file_err;
        h.tick(world, "alpha", false, false, 1.0, true, store::read_world_cb,
               [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
               [](const std::string&, bool, Parsed) {});
        CHECK(h.open == !file_err);
        store::g_fail_disk_read = false;
        h.tick(world, "alpha", false, false, 3.0, true, store::read_world_cb,
               [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
               [](const std::string&, bool, Parsed) {});
        CHECK(h.open);
        CHECK(h.after_save(world, "alpha", false, false, 4.0, true, store::read_world_cb,
                           [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                           [](const std::string&, bool, Parsed) {}, []() {},
                           [&]() { h.cur.put_world("tribe.owners", 1, {7}); }, [&]() { return write_disk(h); }));
        Store loaded;
        CHECK(loaded.parse(store::g_disk_files[path], world) == Parsed::Ok);
        CHECK(loaded.get_world("tribe.owners") != nullptr && loaded.get(offline_key, "progress") != nullptr);
    }

    // 4. Adjacent control: genuinely new slot (profile lookup succeeds, file confirmed absent) initializes and saves cleanly.
    {
        reset_env();
        const std::string fresh_world = "game2/brandnew.spo";
        std::wstring fresh_path = store::file_of(fresh_world, false);
        StoreHost h;
        CHECK(h.tick(fresh_world, "brandnew", false, false, 1.0, true, store::read_world_cb,
                     [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                     [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::Opened);
        CHECK(h.open && h.parsed == Parsed::Empty && store::g_disk_reads == 1);
        CHECK(h.after_save(fresh_world, "brandnew", false, false, 2.0, true, store::read_world_cb,
                           [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                           [](const std::string&, bool, Parsed) {}, []() {},
                           [&]() { h.cur.put_world("tribe.owners", 1, {5}); }, [&]() { return write_disk(h); }));
        Store loaded;
        CHECK(store::g_disk_files.count(fresh_path) == 1 &&
              loaded.parse(store::g_disk_files[fresh_path], fresh_world) == Parsed::Ok &&
              loaded.get_world("tribe.owners") != nullptr);
    }

    // 5. Switching from an open slot A to slot B during profile lookup failure closes A and drops stale queued writes.
    {
        reset_env();
        const std::string slot_b = "game2/beta.spo";
        seed_world(world);
        std::wstring path_b = seed_world(slot_b);
        StoreHost h;
        CHECK(h.tick(world, "alpha", false, false, 1.0, true, store::read_world_cb,
                     [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                     [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::Opened);
        std::string enc;
        CHECK(h.prepare_write(true, true, 10, enc) == StoreHost::WritePrep::Ready && h.queue_pending(enc, 1));
        store::g_fail_profile_lookup = true;
        CHECK(h.tick(slot_b, "beta", false, false, 2.0, true, store::read_world_cb,
                     [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                     [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::WaitingUnreadable);
        CHECK(!h.open && !h.pending.active && h.is_unreadable());
        store::g_fail_profile_lookup = false;
        CHECK(h.tick(slot_b, "beta", false, false, 4.0, true, store::read_world_cb,
                     [](const std::string&) {}, [](const std::string&) {}, [](const std::string&, Parsed) {},
                     [](const std::string&, bool, Parsed) {}) == StoreHost::TickAction::Opened);
        CHECK(h.open && h.cur.world == slot_b && h.cur.get(offline_key, "progress") != nullptr);
        CHECK(store::g_disk_files.count(path_b) == 1);
    }
}

// BUG-2153: open failure, partial I/O read failure, and truncated settings input must preserve the previous preset
// and pending lobby edits without overwriting disk or broadcasting fallback defaults, then recover on retry.
static void test_settings_read_failure_bug2153()
{
    printf("settings read failure (BUG-2153)\n");
    using namespace settings;

    Values defaults, original, out;
    original.v[kPlayerLimit] = 2;
    original.v[kLateJoin] = 0;
    const std::string full = format_file("planet.spo", original);

    // 1. Parser contract: full round-trip, foreign world, legacy files, and every strict truncation prefix.
    CHECK(parse_file_status(full, "planet.spo", defaults, out) == ParseFileStatus::Ok && out == original);
    CHECK(parse_file(full, "planet.spo", defaults, out) && out == original);
    CHECK(parse_file_status(full, "other.spo", defaults, out) == ParseFileStatus::Foreign && out == defaults);
    CHECK(!parse_file(full, "other.spo", defaults, out) && out == defaults);
    for (size_t cut = 0; cut < full.size(); cut++) {
        out = original;
        CHECK(parse_file_status(full.substr(0, cut), "planet.spo", defaults, out) == ParseFileStatus::Incomplete &&
              out == defaults);
    }
    CHECK(parse_file_status(full + "extra 1\n", "planet.spo", defaults, out) == ParseFileStatus::Incomplete);
    CHECK(parse_file_status("world planet.spo\ncount bad\nend\n", "planet.spo", defaults, out) ==
          ParseFileStatus::Incomplete);
    CHECK(parse_file_status("world planet.spo\n", "planet.spo", defaults, out) == ParseFileStatus::Incomplete);
    CHECK(parse_file_status("world planet.spo\ncell.regen 0\nall.lat", "planet.spo", defaults, out) ==
          ParseFileStatus::Incomplete);
    CHECK(parse_file_status("world planet.spo\ncell.regen 0\ngarbage\n", "planet.spo", defaults, out) ==
          ParseFileStatus::Incomplete);
    // Legacy format (no count / end) with valid newline-terminated settings stays readable.
    CHECK(parse_file_status("world planet.spo\r\ncell.regen 0\r\nnope 1\r\nall.dna_pace 9\r\n", "planet.spo", defaults,
                            out) == ParseFileStatus::Ok &&
          out.v[kCellRegen] == 0 && out.v[kDnaPace] == 1);

    // 2. read_stream: partial 20-byte read + I/O error and oversized files return FileRead::Unreadable.
    {
        size_t pos = 0;
        FileRead fr = read_stream("planet.spo", defaults, out, [&](char* buf, size_t cap, size_t& got) {
            if (pos == 0) {
                size_t n = std::min<size_t>(20, std::min(cap, full.size()));
                memcpy(buf, full.data(), n);
                pos = n;
                got = n;
                return true;
            }
            return false; // simulated EIO after 20 bytes
        });
        CHECK(fr == FileRead::Unreadable && out == defaults);
    }
    {
        size_t sent = 0;
        FileRead fr = read_stream("planet.spo", defaults, out, [&](char* buf, size_t cap, size_t& got) {
            if (sent > kMaxFileBytes + 1024) {
                got = 0;
                return true;
            }
            memset(buf, 'a', cap);
            sent += cap;
            got = cap;
            return true;
        });
        CHECK(fr == FileRead::Unreadable && out == defaults);
    }

    // Helper fake settings storage for HostState tests.
    struct FakeSettingsDisk {
        std::map<std::string, std::string> files;
        bool fail_open_once = false;
        bool fail_partial_once = false;
        bool truncate_once = false;
        int load_calls = 0;
        int save_calls = 0;
        int broadcasts = 0;
        int unreadable_cb = 0;
        int recovered_cb = 0;
        int opened_cb = 0;

        FileRead load(const std::string& w, const Values& defs, Values& out_v)
        {
            load_calls++;
            if (fail_open_once) {
                fail_open_once = false;
                out_v = defs;
                return FileRead::Unreadable;
            }
            auto it = files.find(w);
            if (it == files.end()) {
                out_v = defs;
                return FileRead::Missing;
            }
            const std::string& blob = it->second;
            if (truncate_once) {
                truncate_once = false;
                std::string prefix = blob.substr(0, std::min<size_t>(20, blob.size()));
                size_t pos = 0;
                return read_stream(w, defs, out_v, [&](char* buf, size_t cap, size_t& got) {
                    size_t n = std::min(cap, prefix.size() - pos);
                    if (n > 0)
                        memcpy(buf, prefix.data() + pos, n);
                    pos += n;
                    got = n;
                    return true;
                });
            }
            size_t pos = 0;
            bool injected_partial = fail_partial_once;
            if (fail_partial_once)
                fail_partial_once = false;
            return read_stream(w, defs, out_v, [&](char* buf, size_t cap, size_t& got) {
                if (injected_partial) {
                    if (pos == 0) {
                        size_t n = std::min<size_t>(20, std::min(cap, blob.size()));
                        memcpy(buf, blob.data(), n);
                        pos = n;
                        got = n;
                        return true;
                    }
                    return false;
                }
                size_t n = std::min(cap, blob.size() - pos);
                if (n > 0)
                    memcpy(buf, blob.data() + pos, n);
                pos += n;
                got = n;
                return true;
            });
        }
        void save(HostState& st)
        {
            if (st.open_world.empty())
                return;
            files[st.open_world] = format_file(st.open_world, st.cur);
            st.saved++;
            save_calls++;
        }
    };

    auto tick_host = [](HostState& st, FakeSettingsDisk& d, const std::string& w, double now, bool holds = false) {
        return st.tick(
            w, false, true, holds, true, true, false, false, now,
            [&](const std::string& key, Values& v) { return d.load(key, st.defaults, v); },
            [&]() { d.save(st); },
            [&]() {
                st.sent_started = st.started_for(false, false, w, true, holds);
                d.broadcasts++;
            },
            [&](const std::string&) { d.unreadable_cb++; },
            [&](const std::string&) { d.recovered_cb++; },
            [&](const std::string&, Opened) { d.opened_cb++; });
    };

    // 3. Open failure preserves previous preset + pending lobby edit, blocks overwrite/broadcast, then recovers once.
    {
        HostState st;
        st.reset_defaults(defaults);
        FakeSettingsDisk disk;
        disk.files["planet.spo"] = format_file("planet.spo", original);
        Values world2_orig = defaults;
        world2_orig.v[kNameTags] = 1;
        world2_orig.v[kPlayerLimit] = 3;
        disk.files["world2.spo"] = format_file("world2.spo", world2_orig);

        // Host had an earlier non-default preset in memory and makes one explicit lobby edit before opening planet.spo.
        st.cur.v[kAutosave] = 5;
        bool should_save = false, should_bcast = false;
        st.record_edit(kNameTags, 0, true, should_save, should_bcast);
        CHECK(!should_save && should_bcast && st.pending && st.pending_key[kNameTags]);

        disk.fail_open_once = true;
        auto a1 = tick_host(st, disk, "planet.spo", 1.0);
        CHECK(a1 == HostState::TickAction::WaitingUnreadable && st.open_world.empty() && st.is_unreadable());
        CHECK(st.cur.v[kAutosave] == 5 && st.cur.v[kNameTags] == 0); // previous preset + edit preserved
        CHECK(st.pending && st.pending_key[kNameTags]);              // pending edit NOT consumed
        CHECK(st.loaded == 0 && disk.save_calls == 0 && disk.broadcasts == 0 && disk.unreadable_cb == 1);
        // Disk file untouched.
        Values on_disk;
        CHECK(parse_file(disk.files["planet.spo"], "planet.spo", defaults, on_disk) && on_disk == original);

        // Inside retry backoff: no disk spam, still protected.
        int loads_before = disk.load_calls;
        CHECK(tick_host(st, disk, "planet.spo", 1.1) == HostState::TickAction::WaitingUnreadable);
        CHECK(disk.load_calls == loads_before && disk.save_calls == 0 && disk.broadcasts == 0);

        // After retry delay: read succeeds, overlays pending lobby edit ONCE onto stored preset, saves & broadcasts.
        auto a2 = tick_host(st, disk, "planet.spo", 1.3);
        CHECK(a2 == HostState::TickAction::Opened && st.open_world == "planet.spo" && !st.is_unreadable());
        CHECK(disk.recovered_cb == 1 && disk.save_calls == 1 && disk.broadcasts == 1);
        CHECK(!st.pending && !st.pending_key[kNameTags]);
        CHECK(st.cur.v[kPlayerLimit] == 2 && st.cur.v[kLateJoin] == 0 && st.cur.v[kNameTags] == 0 &&
              st.cur.v[kAutosave] == defaults.v[kAutosave]);
        CHECK(parse_file(disk.files["planet.spo"], "planet.spo", defaults, on_disk) && on_disk == st.cur);

        // Steady-state tick does not re-save or re-apply pending edits.
        CHECK(tick_host(st, disk, "planet.spo", 2.0) == HostState::TickAction::FastUnchanged);
        CHECK(disk.save_calls == 1 && disk.broadcasts == 1);

        // Opening world2.spo does NOT receive the already-consumed kNameTags=0 pending edit a second time.
        CHECK(tick_host(st, disk, "world2.spo", 3.0) == HostState::TickAction::Opened);
        CHECK(st.cur.v[kNameTags] == 1 && st.cur.v[kPlayerLimit] == 3);
    }

    // 4. Partial 20-byte read error and truncated file on disk each preserve saved preset until recovery.
    for (int mode : {0, 1}) {
        HostState st;
        st.reset_defaults(defaults);
        FakeSettingsDisk disk;
        disk.files["planet.spo"] = format_file("planet.spo", original);
        if (mode == 0)
            disk.fail_partial_once = true;
        else
            disk.truncate_once = true;

        CHECK(tick_host(st, disk, "planet.spo", 10.0) == HostState::TickAction::WaitingUnreadable);
        CHECK(st.open_world.empty() && st.loaded == 0 && disk.save_calls == 0 && disk.broadcasts == 0);
        Values on_disk;
        CHECK(parse_file(disk.files["planet.spo"], "planet.spo", defaults, on_disk) && on_disk == original);

        CHECK(tick_host(st, disk, "planet.spo", 10.5) == HostState::TickAction::Opened);
        CHECK(st.open_world == "planet.spo" && st.loaded == 1 && disk.save_calls == 1 && disk.broadcasts == 1);
        CHECK(st.cur.v[kPlayerLimit] == 2 && st.cur.v[kLateJoin] == 0);
        CHECK(parse_file(disk.files["planet.spo"], "planet.spo", defaults, on_disk) && on_disk == original);
    }

    // 5. Live edit during unreadable window does not pollute lobby defaults and applies once on recovery;
    //    quitting to menu while unreadable clears unreadable_world without losing lobby edits.
    {
        HostState st;
        st.reset_defaults(defaults);
        FakeSettingsDisk disk;
        disk.files["planet.spo"] = format_file("planet.spo", original);
        disk.fail_open_once = true;
        CHECK(tick_host(st, disk, "planet.spo", 1.0) == HostState::TickAction::WaitingUnreadable);
        bool should_save = true, should_bcast = true;
        st.record_edit(kAutosave, 4, true, should_save, should_bcast);
        CHECK(!should_save && !should_bcast && !st.lobby_sticky && st.pending_key[kAutosave]);
        CHECK(tick_host(st, disk, "planet.spo", 1.5) == HostState::TickAction::Opened);
        CHECK(st.cur.v[kPlayerLimit] == 2 && st.cur.v[kLateJoin] == 0 && st.cur.v[kAutosave] == 4);

        // Unreadable then return to menu before recovery.
        disk.fail_open_once = true;
        CHECK(tick_host(st, disk, "world2.spo", 2.0) == HostState::TickAction::WaitingUnreadable);
        CHECK(st.open_world.empty() && st.unreadable_world == "world2.spo");
        CHECK(tick_host(st, disk, "", 2.1) == HostState::TickAction::Closed);
        CHECK(!st.is_unreadable() && st.open_world.empty());
    }

    // 6. Adjacent controls: clean open keeps 2/0; genuinely missing new world initializes defaults 4/1 and saves.
    {
        HostState st;
        st.reset_defaults(defaults);
        FakeSettingsDisk disk;
        disk.files["planet.spo"] = format_file("planet.spo", original);
        CHECK(tick_host(st, disk, "planet.spo", 1.0) == HostState::TickAction::Opened);
        CHECK(st.loaded == 1 && st.cur.v[kPlayerLimit] == 2 && st.cur.v[kLateJoin] == 0);

        CHECK(tick_host(st, disk, "fresh.spo", 2.0) == HostState::TickAction::Opened);
        CHECK(st.cur == defaults && st.cur.v[kPlayerLimit] == 4 && st.cur.v[kLateJoin] == 1);
        Values on_disk;
        CHECK(parse_file(disk.files["fresh.spo"], "fresh.spo", defaults, on_disk) && on_disk == defaults);
    }
}

// BUG-2135: first session without a persistent kept-file entry must not lose its progress link on a recovery-slot
// read error or a clean-exit kept-file read/write failure.
static void test_rejoin_first_session_recovery_bug2135()
{
    printf("rejoin first-session recovery (BUG-2135)\n");
    using namespace rejoin;

    struct RecoveryIo {
        bool slot_open = true;
        uint64_t slot_token = 0;
        uint64_t slot_pair = 0;
        bool file_exists = false;
        std::string file_text;
        int fail_slot_reads_remaining = 0;
        bool fail_slot_reads_always = false;
        int fail_disk_reads_remaining = 0;
        bool fail_disk_write_once = false;
        int slot_read_calls = 0;
        int slot_write_calls = 0;
        int disk_read_calls = 0;
        uint64_t next_fresh = 5000;
        int64_t now = 1'800'000'000;

        void open_slot() {}
        bool has_slot() const { return slot_open; }
        SlotResult read_slot(uint64_t pair, uint64_t legacy_pair = 0)
        {
            slot_read_calls++;
            if (fail_slot_reads_always || fail_slot_reads_remaining > 0) {
                if (fail_slot_reads_remaining > 0)
                    fail_slot_reads_remaining--;
                return {SlotRead::Unreadable, 0};
            }
            if (!slot_open || !slot_token)
                return {SlotRead::Empty, 0};
            if (!slot_pair || slot_pair == pair || (legacy_pair && slot_pair == legacy_pair))
                return {SlotRead::Ok, slot_token};
            return {SlotRead::Unrelated, 0};
        }
        bool write_slot(uint64_t t, uint64_t pair)
        {
            slot_write_calls++;
            slot_token = t;
            slot_pair = t ? pair : 0;
            return true;
        }
        uint64_t fresh() { return ++next_fresh; }
        int64_t now_unix() const { return now; }
        DiskRead disk_load(KeptFile& f)
        {
            disk_read_calls++;
            f = KeptFile();
            f.ttl = KeptFile::kTtlMonth;
            if (fail_disk_reads_remaining > 0) {
                fail_disk_reads_remaining--;
                return DiskRead::Unreadable;
            }
            if (!file_exists)
                return DiskRead::Missing;
            return f.parse(file_text) ? DiskRead::Ok : DiskRead::Corrupt;
        }
        bool disk_put(const std::string& host, const std::string& name, uint64_t token)
        {
            KeptFile f;
            DiskRead st = disk_load(f);
            if (!disk_put_may_write(st))
                return false;
            if (fail_disk_write_once) {
                fail_disk_write_once = false;
                return false;
            }
            f.ensure_salt(fresh());
            f.put(host, name, token, now);
            file_text = f.text();
            file_exists = true;
            return true;
        }
        uint64_t disk_peek(const std::string& host, const std::string& name) const
        {
            if (!file_exists)
                return 0;
            KeptFile f;
            f.ttl = KeptFile::kTtlMonth;
            return f.parse(file_text) ? f.find(host, name, now) : 0;
        }
    };

    const std::string host_a = "first.test:47810";
    const std::string host_b = "second.test:47810";
    const std::string name = "Player";

    // 1. Adjacent control: crash restart without slot read error recovers original token; host_b unchanged.
    {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok() && io.slot_token == first.token && io.disk_peek(host_a, name) == 0);
        SessionState restart;
        auto second = restart.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(second.ok() && second.token == first.token && second.source == TokenSource::Slot);
        CHECK(restart.clear(io, true) && io.slot_token == 0);
        CHECK(io.disk_peek(host_a, name) == first.token && io.disk_peek(host_b, name) == 2001);
    }

    // 2. Crash restart with one failed recovery-slot read: reports Unreadable, does NOT overwrite slot,
    //    bounded retry recovers original token, and clean exit persists both hosts durably.
    {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok() && io.slot_token == first.token && io.disk_peek(host_a, name) == 0);

        SessionState restart;
        io.fail_slot_reads_remaining = 1;
        io.disk_read_calls = 0;
        int writes_before = io.slot_write_calls;
        auto r1 = restart.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r1.unreadable() && !r1.ok() && r1.token == 0 && r1.slot == SlotRead::Unreadable);
        CHECK(io.slot_token == first.token && io.slot_write_calls == writes_before && io.disk_read_calls == 0);

        PendingJoin pj;
        pj.start(host_a, host_a, name, "prof1", 1.0);
        CHECK(pj.poll(1.05, false, name, "prof1") == PendingJoin::Step::Wait);
        CHECK(pj.poll(1.16, false, name, "prof1") == PendingJoin::Step::RetryNow);
        auto r2 = restart.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r2.ok() && r2.token == first.token && r2.source == TokenSource::Slot && r2.slot == SlotRead::Ok);
        pj.cancel();

        CHECK(restart.clear(io, true) && io.slot_token == 0);
        CHECK(io.disk_peek(host_a, name) == first.token && io.disk_peek(host_b, name) == 2001);
        SessionState later;
        auto r3 = later.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r3.ok() && r3.token == first.token && r3.source == TokenSource::Disk);
    }

    // 3. Persistent recovery-slot read failure: exhausts bounded retries without minting or wiping slot;
    //    quitting via clear(true) leaves unrecovered slot intact so a later healthy launch still recovers.
    {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok() && io.slot_token == first.token);

        SessionState restart;
        PendingJoin pj;
        io.fail_slot_reads_always = true;
        auto r0 = restart.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r0.unreadable() && r0.slot == SlotRead::Unreadable);
        pj.start(host_a, host_a, name, "prof1", 1.0);
        double t = 1.0;
        int attempts = 0;
        PendingJoin::Step step = PendingJoin::Step::Idle;
        while (pj.active) {
            t += PendingJoin::kRetryDelay + 0.01;
            CHECK(pj.poll(t, false, name, "prof1") == PendingJoin::Step::RetryNow);
            auto rr = restart.lookup_join(io, host_a, host_a, host_a, name, false, true);
            CHECK(rr.unreadable() && rr.slot == SlotRead::Unreadable && io.slot_token == first.token);
            attempts++;
            step = pj.on_still_unreadable(t);
        }
        CHECK(attempts == PendingJoin::kMaxRetries && step == PendingJoin::Step::Exhausted);

        // Exiting after failed lookup must NOT wipe the unrecovered slot!
        io.fail_slot_reads_always = false;
        restart.clear(io, true);
        CHECK(io.slot_token == first.token && io.disk_peek(host_b, name) == 2001);

        // Next healthy restart recovers first.token!
        SessionState healthy;
        auto ok = healthy.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(ok.ok() && ok.token == first.token && ok.source == TokenSource::Slot);
    }

    // 4. Clean exit with kept-file read failure AND separately kept-file write failure:
    //    clear(io, true) returns false and preserves the recovery slot; next restart recovers and then confirms.
    for (int exit_fault : {0, 1}) {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok() && io.slot_token == first.token && io.disk_peek(host_a, name) == 0);

        if (exit_fault == 0)
            io.fail_disk_reads_remaining = 1;
        else
            io.fail_disk_write_once = true;
        CHECK(!first_sess.clear(io, true));
        CHECK(io.slot_token == first.token && io.disk_peek(host_a, name) == 0 && io.disk_peek(host_b, name) == 2001);

        // Next process recovers original token from the preserved recovery slot.
        SessionState next_sess;
        auto rec = next_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(rec.ok() && rec.token == first.token && rec.source == TokenSource::Slot);

        // Durable clean exit now succeeds and clears the recovery slot.
        CHECK(next_sess.clear(io, true));
        CHECK(io.slot_token == 0 && io.disk_peek(host_a, name) == first.token && io.disk_peek(host_b, name) == 2001);

        // Third process loads from kept-file cleanly.
        SessionState third_sess;
        auto third = third_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(third.ok() && third.token == first.token && third.source == TokenSource::Disk);
    }

    // 5. Unrelated slot pair (another host or different player name) is NOT unreadable and never leaks host_a's token.
    {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok());
        io.fail_disk_reads_remaining = 1;
        CHECK(!first_sess.clear(io, true) && io.slot_token == first.token);

        // Joining host_b sees SlotRead::Unrelated and loads host_b's own 2001 token cleanly.
        SessionState other_host;
        auto rb = other_host.lookup_join(io, host_b, host_b, host_b, name, false, true);
        CHECK(rb.ok() && rb.token == 2001 && rb.source == TokenSource::Disk && rb.slot == SlotRead::Unrelated);

        // Same host under a different player name sees SlotRead::Unrelated and mints a distinct token.
        io.slot_token = first.token;
        io.slot_pair = SlotLine::pair_of(host_a, name);
        SessionState other_name;
        auto rn = other_name.lookup_join(io, host_a, host_a, host_a, "OtherPlayer", false, true);
        CHECK(rn.ok() && rn.token != first.token && rn.slot == SlotRead::Unrelated);
    }

    // 6. Explicit forget (keep == false), net.rejoin_disk off (disk_fix == false), and TTL retention rules preserved.
    {
        RecoveryIo io;
        SessionState s1;
        auto r1 = s1.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r1.ok() && io.slot_token == r1.token);
        CHECK(s1.clear(io, false)); // explicit forget clears recovery slot without writing kept-file
        CHECK(io.slot_token == 0 && io.disk_peek(host_a, name) == 0);
        SessionState s2;
        auto r2 = s2.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r2.ok() && r2.token != r1.token);

        // disk_fix == false (net.rejoin_disk off): clean leave clears slot so restart starts fresh.
        CHECK(s2.clear(io, true, false) && io.slot_token == 0 && io.disk_peek(host_a, name) == 0);

        // Retention: confirmed clean exit clears slot; after TTL expires, a fresh token is minted.
        SessionState s3;
        auto r3 = s3.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r3.ok() && s3.clear(io, true) && io.slot_token == 0 && io.disk_peek(host_a, name) == r3.token);
        io.now += KeptFile::kTtlMonth + 10;
        SessionState s4;
        auto r4 = s4.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(r4.ok() && r4.token != r3.token && r4.source == TokenSource::FreshNoEntry);
    }

    // 7. Adjacent control: clean exit without error persists host_a, clears slot, and next restart recovers.
    {
        RecoveryIo io;
        CHECK(io.disk_put(host_b, name, 2001));
        SessionState first_sess;
        auto first = first_sess.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(first.ok() && first_sess.clear(io, true));
        CHECK(io.slot_token == 0 && io.disk_peek(host_a, name) == first.token && io.disk_peek(host_b, name) == 2001);
        SessionState later;
        auto third = later.lookup_join(io, host_a, host_a, host_a, name, false, true);
        CHECK(third.ok() && third.token == first.token && third.source == TokenSource::Disk);
    }
}

// BUG-2150: console adoption and test save must verify the live resolved slot against the open store
// before touching any feature callbacks or writing disk.
static void test_command_slot_mismatch_bug2150()
{
    printf("console adoption and save slot verification (BUG-2150)\n");
    using namespace store;

    const std::string slot_a = "game1/planet.spo";
    const std::string slot_b = "game2/planet.spo"; // Same planet name in another folder.
    const std::string src_a = pstore::stable_key(99, "t:aaaa");
    const std::string src_b = pstore::stable_key(99, "t:bbbb");
    const std::string dst = key_of(1);
    const std::string legacy_blob =
        "cfg 1 1 1 1 1 300 3 1\nchr name:Alice 150\nhisk 4 1 name:Alice 150 Galaxy Core\ncore name:Alice 1\n";

    auto do_tick = [](std::string_view resolved) {
        g_host.tick(resolved, "planet.spo", false, false, 1.0, true, read_world_cb, [](const std::string&) {},
                    [](const std::string&) {}, [](const std::string&, Parsed) {},
                    [](const std::string&, bool, Parsed) {});
    };
    auto flush_queued = []() {
        pstore::StoreHost::PendingWrite j;
        if (!g_host.take_pending_checked(j))
            return false;
        std::wstring wp = file_of(j.world, true);
        g_disk_files[wp] = j.text;
        g_host.writes++;
        return true;
    };
    auto seed_disk_store = [](const std::string& w, const std::string& key, const std::string& name, uint8_t badge,
                              const rivals::PersistedWorld* rw) {
        Store s;
        s.reset(w);
        if (!key.empty())
            CHECK(s.put(key, name, "space.badges", 1, {badge}, 20));
        if (rw)
            CHECK(s.put_world("rivals.state", 1, rw->encode()));
        g_disk_files[file_of(w, false)] = s.text();
    };
    auto load_disk = [](const std::string& w, Store& out) -> bool {
        auto it = g_disk_files.find(file_of(w, false));
        if (it == g_disk_files.end())
            return false;
        return out.parse(it->second, w) == Parsed::Ok;
    };
    auto reset_case = [&](bool seed_b_player) {
        g_use_store_host_write = true;
        g_test_is_client = false;
        g_test_in_scenario = false;
        g_fail_profile_lookup = false;
        g_fail_disk_read = false;
        g_disk_files.clear();
        g_host = {};
        saved = {};
        live = {};
        CHECK(saved.decode({legacy_blob.begin(), legacy_blob.end()}));
        live.history = saved.history;
        session.roster = {{0, "Host", ""}, {1, "NewPlayer", ""}};
        seed_disk_store(slot_a, src_a, "AliceOrd", 7, &saved);
        if (seed_b_player) {
            rivals::PersistedWorld rw_b;
            const std::string b_blob =
                "cfg 1 1 1 1 1 300 3 1\nchr name:Bob 200\nhisk 4 1 name:Bob 200 Galaxy Core\ncore name:Bob 1\n";
            CHECK(rw_b.decode({b_blob.begin(), b_blob.end()}));
            seed_disk_store(slot_b, src_b, "BobOrd", 9, &rw_b);
        }
        do_tick(slot_a);
        CHECK(g_host.open && g_host.cur.world == slot_a);
        g_cb_opened = g_cb_save = g_cb_adopt = g_cb_collect = 0;
    };

    // 1. Legacy Rivals adoption BEFORE next store tick when resolved slot moved to B (same planet name!) or empty.
    for (const std::string& resolved : {slot_b, std::string("")}) {
        reset_case(true);
        const std::string a_before = g_disk_files.at(file_of(slot_a, false));
        const std::string b_before = g_disk_files.at(file_of(slot_b, false));
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "name:Alice"};
        int rc = command(4, argv, nullptr, resolved);
        CHECK(rc != 0);
        CHECK(g_cb_opened == 0 && g_cb_save == 0 && g_cb_adopt == 0 && g_cb_collect == 0);
        CHECK(!g_host.pending.active && g_host.writes == 0);
        CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
        CHECK(g_disk_files.at(file_of(slot_b, false)) == b_before);
        CHECK(saved.has_owner("name:Alice") && !saved.has_owner(dst));
    }

    // 2. Ordinary adoption BEFORE next store tick when resolved slot moved to B or empty.
    for (const std::string& resolved : {slot_b, std::string("")}) {
        reset_case(true);
        const std::string a_before = g_disk_files.at(file_of(slot_a, false));
        const std::string b_before = g_disk_files.at(file_of(slot_b, false));
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "AliceOrd"};
        int rc = command(4, argv, nullptr, resolved);
        CHECK(rc != 0);
        CHECK(g_cb_opened == 0 && g_cb_save == 0 && g_cb_adopt == 0 && g_cb_collect == 0);
        CHECK(!g_host.pending.active && g_host.writes == 0);
        CHECK(g_host.cur.get(src_a, "space.badges") != nullptr && g_host.cur.get(dst, "space.badges") == nullptr);
        CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
        CHECK(g_disk_files.at(file_of(slot_b, false)) == b_before);
    }

    // 3. Unresolved test-only `coop.store save` BEFORE next store tick must NOT write stale slot A.
    {
        reset_case(false);
        const std::string a_before = g_disk_files.at(file_of(slot_a, false));
        const char* argv[] = {"coop.store", "save"};
        for (const std::string& bad : {std::string(""), std::string("planet.spo")}) {
            int rc = command(2, argv, nullptr, bad);
            CHECK(rc != 0);
            CHECK(g_cb_collect == 0 && !g_host.pending.active && g_host.writes == 0);
            CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
        }
        // Unreadable slot B during `coop.store save` must refuse without collecting or touching A.
        g_fail_disk_read = true;
        CHECK(command(2, argv, nullptr, slot_b) != 0);
        CHECK(g_cb_collect == 0 && !g_host.pending.active && g_host.writes == 0);
        CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
        g_fail_disk_read = false;
        // Same after unresolved tick.
        do_tick("");
        CHECK(!g_host.open);
        CHECK(command(2, argv, nullptr, "") != 0 && !g_host.pending.active);
    }

    // 4. Reverse order (tick B first, then command with B): empty B refuses; populated B updates ONLY B, never A.
    {
        reset_case(false);
        const std::string a_before = g_disk_files.at(file_of(slot_a, false));
        do_tick(slot_b);
        CHECK(g_host.open && g_host.cur.world == slot_b);
        saved = {};
        live = {};
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "AliceOrd"};
        CHECK(command(4, argv, nullptr, slot_b) != 0);
        CHECK(!g_host.pending.active && g_host.writes == 0);
        CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
    }
    {
        reset_case(true);
        const std::string a_before = g_disk_files.at(file_of(slot_a, false));
        do_tick(slot_b);
        CHECK(g_host.open && g_host.cur.world == slot_b);
        const auto* rec_b = g_host.cur.get_world("rivals.state");
        CHECK(rec_b && saved.decode(rec_b->data));
        live.history = saved.history;
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "BobOrd"};
        CHECK(command(4, argv, nullptr, slot_b) == 0);
        CHECK(!g_host.pending.active);
        Store parsed_b;
        CHECK(load_disk(slot_b, parsed_b) && parsed_b.get(dst, "space.badges") != nullptr &&
              parsed_b.get(dst, "space.badges")->data == bytes({9}) && parsed_b.get(src_b, "space.badges") == nullptr);
        CHECK(g_disk_files.at(file_of(slot_a, false)) == a_before);
    }

    // 5. Adjacent controls: matching slot A (normalized and raw Windows path) succeeds for legacy, ordinary, and save;
    //    scenario mode still refuses adoption even when slot A stays open.
    {
        reset_case(true);
        g_test_in_scenario = true;
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "name:Alice"};
        CHECK(command(4, argv, nullptr, slot_a) != 0 && g_cb_opened == 0 && g_cb_adopt == 0 && g_host.writes == 0);
        g_test_in_scenario = false;

        CHECK(command(4, argv, nullptr, "C:\\Spore\\Games\\Game1\\Planet.spo") == 0);
        Store parsed_a;
        CHECK(load_disk(slot_a, parsed_a));
        rivals::PersistedWorld rw;
        CHECK(parsed_a.get_world("rivals.state") && rw.decode(parsed_a.get_world("rivals.state")->data));
        CHECK(rw.has_owner(dst) && !rw.has_owner("name:Alice"));

        const char* ord[] = {"coop.store", "adopt", "NewPlayer", "AliceOrd"};
        CHECK(command(4, ord, nullptr, slot_a) == 0);
        CHECK(!g_host.pending.active);
        CHECK(load_disk(slot_a, parsed_a) && parsed_a.get(dst, "space.badges") != nullptr &&
              parsed_a.get(src_a, "space.badges") == nullptr);

        const char* save_argv[] = {"coop.store", "save"};
        CHECK(command(2, save_argv, nullptr, slot_a) == 0 && g_host.pending.active && g_host.pending.world == slot_a);
        CHECK(flush_queued());
    }

    g_use_store_host_write = false;
    g_test_is_client = false;
    g_test_in_scenario = false;
}

// Exercise the actual civ_wallet store callbacks (host_store_tick, disk_save, Feature registration) with StoreHost.
namespace civ_wallet_store_harness {
static constexpr int M = 0, SK_INFO = 0;
static constexpr uint8_t K_SET = 2;
static bool g_setting_on = true;
static bool g_is_host = true;
static uint32_t g_civ_epoch = 3;
static bool setting() { return g_setting_on; }
static bool host() { return g_is_host; }
static void send(uint8_t, uint8_t, uint32_t, double) {}
struct FakeSession {
    std::string name_of(uint8_t) const { return "Test"; }
    void log(int, int, const char*, ...) {}
};
static FakeSession g_dummy;
static FakeSession* H = &g_dummy;
struct {
    FakeSession* sess = &g_dummy;
} C;
static struct {
    uint32_t sets = 0;
} g_n;
namespace modes {
static constexpr int kCiv = 1;
}
namespace game {
static uint32_t stage_epoch(int) { return g_civ_epoch; }
}
namespace store {
struct Feature {
    const char* name = "";
    void (*save)(pstore::Store&, int64_t) = nullptr;
    void (*adopt)(const std::string&, const std::string&) = nullptr;
    void (*opened)() = nullptr;
};
static pstore::StoreHost g_host;
static bool g_save_opened_fix = true;
static std::vector<Feature>& features()
{
    static std::vector<Feature> v;
    return v;
}
static bool add(Feature f)
{
    features().push_back(f);
    return true;
}
static pstore::Store* world() { return g_host.open ? &g_host.cur : nullptr; }
static uint32_t serial() { return g_host.serial; }
static std::string world_name() { return g_host.open ? g_host.cur.world : ""; }
static std::string key_of(uint8_t) { return pstore::stable_key(123, "player"); }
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
    for (auto& f : features())
        if (f.save)
            f.save(g_host.cur, 1000);
}
} // namespace store
namespace civ_wallet {
#define CIV_WALLET_STORE_ONLY
#include "civ_wallet.cpp"
#undef CIV_WALLET_STORE_ONLY
} // namespace civ_wallet
} // namespace civ_wallet_store_harness

// BUG-2134: Civ wallet records must never cross slots when a save opens slot B before the wallet tick.
static void test_civ_wallet_save_slot_switch_bug2134()
{
    printf("civ wallet save-driven slot switch (BUG-2134)\n");
    using namespace civ_wallet_store_harness;
    using namespace civ_wallet_store_harness::civ_wallet;
    namespace st = civ_wallet_store_harness::store;

    const std::string slot_a = "game1/test.spo";
    const std::string slot_b = "game2/test.spo"; // Identical planet name, different slot.
    const std::string fresh = "game3/fresh.spo";
    const std::string key = st::key_of(1);
    std::map<std::string, std::string> disk;

    auto seed = [&](const std::string& w, int money) {
        pstore::Store s;
        s.reset(w);
        pstore::Out o;
        o.i32(money);
        CHECK(s.put(key, "Test", pstore::kRecCivWallet, civwallet::kRecVer, o.d, 1000));
        CHECK(s.encode_checked(disk[w]));
    };
    auto read_money = [&](const std::string& w, int& out) -> bool {
        auto it = disk.find(w);
        if (it == disk.end())
            return false;
        pstore::Store s;
        if (s.parse(it->second, w) != Parsed::Ok)
            return false;
        const pstore::Record* r = s.get(key, pstore::kRecCivWallet);
        if (!r || !civwallet::stored_ok(r->ver, r->data.size()))
            return false;
        pstore::In in(r->data);
        out = in.i32();
        return true;
    };
    auto rd = [&](const std::string& w, std::string& out) {
        auto it = disk.find(w);
        if (it == disk.end())
            return pstore::Got::Missing;
        out = it->second;
        return pstore::Got::Text;
    };
    auto noop = [](auto&&...) {};
    auto tick_slot = [&](const std::string& w) {
        st::g_host.tick(w, "test.spo", false, false, 10.0, true, rd, noop, noop, noop, noop);
        host_store_tick();
    };
    auto save_slot = [&](const std::string& w) {
        auto& h = st::g_host;
        bool ok = h.after_save(
            w, "test.spo", false, false, 10.2, true, rd, noop, noop, noop, noop, st::opened_by_save, st::collect,
            [&]() {
                std::string text;
                if (h.prepare_write(false, disk.count(h.cur.world) != 0, 1000, text) !=
                    pstore::StoreHost::WritePrep::Ready)
                    return false;
                return h.write_sync(text, [&](const std::string& dst, const std::string& data) {
                    disk[dst] = data;
                    return true;
                });
            });
        CHECK(ok);
    };
    auto reset_case = [&]() {
        disk.clear();
        st::g_host = {};
        st::g_save_opened_fix = true;
        g_setting_on = true;
        g_is_host = true;
        g_civ_epoch = 3;
        g_store_serial = 0;
        g_store_world.clear();
        g_bound_epoch = 0;
        g_provisional_epoch = 0;
        g_host_epoch = 0;
        g_guests.clear();
        g_kept.clear();
        g_kept_name.clear();
    };

    // 1 & 2: Save opens B before wallet tick (both without and with active guest ledger 33300 in A),
    //        plus adjacent controls with B wallet tick before save.
    for (bool tick_b_first : {false, true}) {
        for (bool live_guest : {false, true}) {
            reset_case();
            seed(slot_a, 11100);
            seed(slot_b, 22200);
            tick_slot(slot_a);
            CHECK(g_kept.count(key) == 1 && g_kept.at(key) == 11100.0);
            if (live_guest) {
                Guest& g = g_guests[1];
                g.key = key;
                g.name = "Test";
                g.have = true;
                g.led.set(1, 33300.0);
            }
            if (tick_b_first)
                tick_slot(slot_b);
            save_slot(slot_b);
            tick_slot(slot_b);
            int val_a = 0, val_b = 0;
            CHECK(read_money(slot_a, val_a) && val_a == 11100);
            CHECK(read_money(slot_b, val_b) && val_b == 22200);
            CHECK(g_kept.count(key) == 1 && g_kept.at(key) == 22200.0);
            if (live_guest)
                CHECK(!g_guests[1].have);
            // Reopen A and B independently to confirm full separation.
            tick_slot(slot_a);
            CHECK(g_kept.at(key) == 11100.0);
            tick_slot(slot_b);
            CHECK(g_kept.at(key) == 22200.0);
        }
    }

    // 3: Even if save_opened callback is disabled, disk_save must hold collection when bound slot/serial mismatches!
    {
        reset_case();
        seed(slot_a, 11100);
        seed(slot_b, 22200);
        tick_slot(slot_a);
        Guest& g = g_guests[1];
        g.key = key;
        g.name = "Test";
        g.have = true;
        g.led.set(1, 33300.0);
        st::g_save_opened_fix = false;
        save_slot(slot_b);
        int val_a = 0, val_b = 0;
        CHECK(read_money(slot_a, val_a) && val_a == 11100);
        CHECK(read_money(slot_b, val_b) && val_b == 22200);
    }

    // 4: First binding of a brand-new unsaved Civ campaign preserves provisional guest wallet (both active and left,
    //    via either first save or first tick), while an epoch change discards stale provisional wallets before binding B.
    for (bool via_tick : {false, true}) {
        for (bool guest_left : {false, true}) {
            reset_case();
            Guest& g = g_guests[1];
            g.key = key;
            g.name = "Test";
            g.have = true;
            g.led.set(1, 5000.0);
            keep(g);
            if (guest_left)
                g_guests.erase(1);
            if (via_tick)
                tick_slot(fresh);
            save_slot(fresh);
            int val_f = 0;
            CHECK(read_money(fresh, val_f) && val_f == 5000);
            CHECK(g_kept.count(key) == 1 && g_kept.at(key) == 5000.0);
        }
    }
    {
        reset_case();
        seed(slot_b, 22200);
        Guest& g = g_guests[1];
        g.key = key;
        g.name = "Test";
        g.have = true;
        g.led.set(1, 5000.0);
        keep(g);
        g_civ_epoch = 4; // Quit unsaved campaign to another Civ epoch before binding slot B.
        save_slot(slot_b);
        int val_b = 0;
        CHECK(read_money(slot_b, val_b) && val_b == 22200);
        CHECK(!g_guests[1].have && g_kept.at(key) == 22200.0);
    }

    // 5: Same-slot reopening in the same Civ epoch (coop.store hold) preserves live balance 15000;
    //    reopening after a Civ epoch change (LoadGame) discards unsaved 15000 and restores disk 11100.
    {
        reset_case();
        seed(slot_a, 11100);
        tick_slot(slot_a);
        Guest& g = g_guests[1];
        g.key = key;
        g.name = "Test";
        g.have = true;
        g.led.set(1, 15000.0);
        keep(g);
        st::g_host.set_hold(true);
        save_slot(slot_a);
        int val_a = 0;
        CHECK(read_money(slot_a, val_a) && val_a == 15000);
        CHECK(g_guests[1].have);

        // Now modify live unsaved balance to 19000, advance Civ epoch (LoadGame), and reopen slot A -> restores 15000!
        g_guests[1].led.set(2, 19000.0);
        keep(g_guests[1]);
        g_civ_epoch = 4;
        st::g_host.set_hold(true);
        save_slot(slot_a);
        CHECK(read_money(slot_a, val_a) && val_a == 15000);
        CHECK(!g_guests[1].have && g_kept.at(key) == 15000.0);
    }
}

// Exercise the actual production autosave.cpp + store.cpp save-age queries and StoreHost.
namespace autosave_test_harness {
static double g_now = 0.0;
static bool g_host_role = true;
static bool g_connected = true;
static uint32_t g_mode_id = 1;
static int g_stage_idx = 0;
static int g_autosave_minutes = 10;
static bool g_save_game_ok = true;
static std::string g_save_game_err = "busy";
static int g_save_game_calls = 0;
static bool g_defer_outside_frame = false;
static std::vector<std::pair<void (*)(void*), void*>> g_outside_tasks;
static std::vector<std::string> g_host_notices;
static std::vector<std::string> g_peer_notices;
static const char* g_pause_reason = nullptr;
static const char* g_crisis_reason = nullptr;
static bool g_cinematic = false;
static bool g_save_busy = false;
static bool g_saved_box = false;
static ::world::SaveReqTracker g_save_tracker;
static uint64_t g_last_posted_req = 0;

struct HostStub {
    double time_seconds() const { return g_now; }
    void log(int, int, const char*, ...) const {}
    void run_outside_frame(void (*fn)(void*), void* p) const
    {
        if (g_defer_outside_frame)
            g_outside_tasks.push_back({fn, p});
        else
            fn(p);
    }
};
static HostStub g_host_stub;
static const HostStub* H = &g_host_stub;
static constexpr int M = 0, SK_INFO = 1;

namespace net {
using ::net::MSG_NOTICE;
using ::net::Role;
using ::net::Writer;
struct Session {
    Role role() const { return g_host_role ? Role::Host : Role::Client; }
    bool connected() const { return g_connected; }
    void broadcast_reliable(uint8_t type, const Writer& w)
    {
        if (type == MSG_NOTICE && !w.data.empty()) {
            size_t len = w.data[0];
            if (1 + len <= w.data.size())
                g_peer_notices.emplace_back((const char*)w.data.data() + 1, len);
        }
    }
};
} // namespace net
static net::Session g_sess_stub;
static net::Session* S = &g_sess_stub;

namespace i18n {
static const char* tr(const char* s) { return s; }
}
namespace settings {
static constexpr int kAutosave = 0;
static int get(int) { return g_autosave_minutes; }
static int autosave_minutes(int v) { return v; }
}
namespace stage_epoch {
static int index_of(uint32_t) { return g_stage_idx; }
}
namespace game {
static uint32_t mode_id() { return g_mode_id; }
}
namespace tribe {
static const char* autosave_crisis_reason() { return g_crisis_reason; }
}
namespace world {
static bool cinematic_playing() { return g_cinematic; }
static bool save_busy() { return g_save_busy; }
static bool saved_box_up() { return g_saved_box; }
static const char* share_pause_block_reason() { return g_pause_reason; }
static bool save_game(std::string& err, uint64_t autosave_req = 0)
{
    g_save_game_calls++;
    if (!g_save_game_ok) {
        err = g_save_game_err;
        return false;
    }
    g_last_posted_req = autosave_req;
    g_save_tracker.on_posted(autosave_req, (uint64_t)(g_now * 1000.0), true);
    return true;
}
static uint64_t confirmed_autosave_req() { return g_save_tracker.confirmed_req; }
} // namespace world
namespace store {
static double since_save()
{
    ::store::g_test_now = g_now;
    return ::store::since_save();
}
static uint32_t campaign_saves() { return ::store::campaign_saves(); }
static std::string last_saved_world() { return ::store::last_saved_world(); }
static double last_saved_at() { return ::store::last_saved_at(); }
static std::string world_name() { return ::store::world_name(); }
} // namespace store

namespace autosave {
using ::autosave::Clock;
using ::autosave::kConfirm;
using ::autosave::kMilestoneDelay;
using ::autosave::kRearm;
using ::autosave::kRetry;
static std::function<void(const std::string&)> g_feed = [](const std::string& s) { g_host_notices.push_back(s); };
static bool g_fix = true;
} // namespace autosave

#define AUTOSAVE_TEST_ONLY
#include "autosave.cpp"
#undef AUTOSAVE_TEST_ONLY

static void reset_all()
{
    g_now = 1.0;
    ::store::g_test_now = 1.0;
    ::store::g_host = {};
    ::store::g_test_is_client = false;
    ::store::g_test_in_scenario = false;
    ::store::g_fail_disk_read = false;
    ::store::g_fail_profile_lookup = false;
    ::store::g_disk_files.clear();
    g_host_role = true;
    g_connected = true;
    g_mode_id = 1;
    g_stage_idx = 0;
    g_autosave_minutes = 10;
    g_save_game_ok = true;
    g_save_game_err = "busy";
    g_save_game_calls = 0;
    g_defer_outside_frame = false;
    g_outside_tasks.clear();
    g_host_notices.clear();
    g_peer_notices.clear();
    g_pause_reason = nullptr;
    g_crisis_reason = nullptr;
    g_cinematic = false;
    g_save_busy = false;
    g_saved_box = false;
    g_save_tracker = {};
    g_last_posted_req = 0;
    autosave::g_fix = true;
    autosave::g_clock = {};
    autosave::g_world.clear();
    autosave::g_stage = -1;
    autosave::g_saves_seen = 0;
    autosave::g_test_interval = 0.0;
    autosave::g_task = false;
    autosave::g_task_world.clear();
    autosave::g_next_req = 0;
    autosave::g_posted_req = 0;
    autosave::g_posted_world.clear();
    autosave::g_posted_why.clear();
    autosave::g_last_why.clear();
    autosave::g_by_why[0] = autosave::g_by_why[1] = autosave::g_by_why[2] = 0;
    autosave::g_crisis_defer_until = 0.0;
    autosave::g_crisis_reason.clear();
}

static void tick_world(std::string_view slot, std::string_view planet = "planet.spo")
{
    ::store::g_test_now = g_now;
    auto noop = [](auto&&...) {};
    ::store::g_host.tick(slot, planet, ::store::g_test_is_client, ::store::g_test_in_scenario, g_now, true,
                         ::store::read_world_cb, noop, noop, noop, noop);
    autosave::tick();
}

enum class SaveKind { Autosave, Manual, WorldShare, DirectExit };

static bool save_world(std::string_view slot, std::string_view planet = "planet.spo", bool client = false,
                       bool scenario = false, SaveKind kind = SaveKind::Autosave)
{
    ::store::g_test_now = g_now;
    uint64_t now_ms = (uint64_t)(g_now * 1000.0);
    if (kind == SaveKind::Autosave) {
        uint64_t popped = 0;
        g_save_tracker.on_handler(now_ms, false, popped);
    } else if (kind == SaveKind::WorldShare) {
        std::string err;
        world::save_game(err, 0);
        // Simulate handler consuming this world-share post without touching an unrelated earlier queued autosave,
        // or set active_req = 0 directly as a non-autosave save accepted by the engine.
        g_save_tracker.active_req = 0;
    } else if (kind == SaveKind::Manual) {
        // Player's manual save does not confirm an autosave request.
        g_save_tracker.active_req = 0;
    }
    auto noop = [](auto&&...) {};
    bool ok = ::store::g_host.after_save(slot, planet, client, scenario, g_now, true, ::store::read_world_cb, noop,
                                         noop, noop, noop, []() {}, []() {}, []() { return true; });
    if (ok && kind != SaveKind::Manual && kind != SaveKind::WorldShare && kind != SaveKind::DirectExit)
        g_save_tracker.on_host_save();
    else if (ok)
        g_save_tracker.on_host_save(); // active_req is 0 for Manual/WorldShare/DirectExit so confirmed_req stays unchanged
    autosave::tick();
    return ok;
}
} // namespace autosave_test_harness

// BUG-2145: F9 displayed save age must bind to the full resolved slot, hide unverified times,
// preserve same-slot reopen, and associate the first named save correctly.
static void test_f9_save_time_slot_binding_bug2145()
{
    printf("f9 save age slot binding (BUG-2145)\n");
    namespace ah = autosave_test_harness;

    // 1. Save A at 2 s, close A at 4 s, open B (same planet name, different slot) at 6 s ->
    //    F9 must NOT show A's timestamp while closed or in B.
    ah::reset_all();
    ah::g_now = 1.0;
    ah::tick_world("game1/planet.spo");
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet (autosave on)");

    ah::g_now = 2.0;
    CHECK(ah::save_world("game1/planet.spo"));
    CHECK(ah::store::since_save() == 0.0);
    CHECK(ah::autosave::saved_line() == "saved just now (autosave on)");

    ah::g_now = 4.0;
    ::store::g_host.close_world();
    ah::autosave::tick();
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet");

    ah::g_now = 6.0;
    ah::tick_world("game2/planet.spo");
    CHECK(ah::store::world_name() == "game2/planet.spo");
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet (autosave on)");

    // 2. Direct slot switch (raw Windows paths, same planet name) without closing first -> no leak.
    ah::g_now = 7.0;
    CHECK(ah::save_world("C:\\Spore\\Games\\Game2\\Planet.spo"));
    CHECK(ah::autosave::saved_line() == "saved just now (autosave on)");
    ah::g_now = 8.0;
    ah::tick_world("C:\\Spore\\Games\\Game3\\Planet.spo");
    CHECK(ah::store::world_name() == "game3/planet.spo");
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet (autosave on)");

    // 3. Adjacent control: same-slot reopen retains A's legitimate timestamp (both via menu and via B).
    ah::g_now = 70.0;
    ah::tick_world("game1/planet.spo");
    CHECK(ah::store::world_name() == "game1/planet.spo");
    CHECK(ah::store::since_save() == 68.0);
    CHECK(ah::autosave::saved_line() == "saved 1 min ago (autosave on)");

    // 4. Adjacent control: first named save assigns the first full slot name and retains its timestamp.
    ah::reset_all();
    ah::g_now = 1.0;
    ah::tick_world("", "");
    CHECK(ah::store::world_name().empty() && ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet");

    ah::g_now = 5.0;
    CHECK(ah::save_world("C:\\Spore\\Games\\Game4\\FirstPlanet.spo", "FirstPlanet.spo"));
    CHECK(ah::store::world_name() == "game4/firstplanet.spo");
    CHECK(ah::store::since_save() == 0.0);
    CHECK(ah::autosave::saved_line() == "saved just now (autosave on)");

    ah::g_now = 7.5;
    ah::tick_world("game4/firstplanet.spo", "FirstPlanet.spo");
    CHECK(ah::store::since_save() == 2.5);
    CHECK(ah::autosave::saved_line() == "saved just now (autosave on)");

    // 5. Unverified saves (unresolved slot, client, scenario, unreadable) never leak or fabricate save age.
    ah::reset_all();
    ah::g_now = 1.0;
    ah::tick_world("game2/planet.spo");
    CHECK(ah::store::since_save() < 0.0);
    ah::g_now = 3.0;
    CHECK(!ah::save_world("", "snapshot.spo"));
    CHECK(!ah::save_world("planet.spo", "planet.spo"));
    CHECK(!ah::save_world("game2/planet.spo", "planet.spo", true, false));
    CHECK(!ah::save_world("game2/planet.spo", "planet.spo", false, true));
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet (autosave on)");

    // Scenario mode hides active campaign save age while in GA, and restores real campaign age on return.
    ah::g_now = 4.0;
    CHECK(ah::save_world("game2/planet.spo"));
    CHECK(ah::store::since_save() == 0.0);
    ::store::g_test_in_scenario = true;
    ah::g_now = 9.0;
    CHECK(ah::store::since_save() < 0.0);
    CHECK(!ah::save_world("game2/planet.spo", "planet.spo", false, true));
    ::store::g_test_in_scenario = false;
    ah::g_now = 10.0;
    CHECK(ah::store::since_save() == 6.0);

    // Unreadable store during after_save keeps save age hidden while closed.
    ah::reset_all();
    ::store::g_fail_disk_read = true;
    ah::g_now = 2.0;
    CHECK(!ah::save_world("game5/locked.spo", "locked.spo"));
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet");
    ::store::g_fail_disk_read = false;

    // Adjacent control: opening B without any prior save of A reports not saved yet.
    ah::reset_all();
    ah::g_now = 6.0;
    ah::tick_world("game2/planet.spo");
    CHECK(ah::store::since_save() < 0.0);
    CHECK(ah::autosave::saved_line() == "not saved yet (autosave on)");
}

// BUG-2144: Autosave must announce completion only once on a confirmed campaign write matching
// the outstanding autosave request and world, never on post, refusal, timeout, manual save,
// snapshot, or another slot.
static void test_autosave_confirmed_completion_bug2144()
{
    printf("autosave confirmed completion (BUG-2144)\n");
    namespace ah = autosave_test_harness;

    auto start_world_a = [&]() {
        ah::reset_all();
        ah::g_now = 1.0;
        ah::tick_world("game1/planet.spo");
    };

    // 1. Refused post produces zero notices and retains retry path; retry queues silently until confirmed.
    {
        start_world_a();
        ah::g_save_game_ok = false;
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.refused == 1 && ah::autosave::g_clock.posted == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_save_game_ok = true;
        ah::g_now = 8.0 + autosave::kRetry;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
    }

    // 2. Queued post must NOT announce before confirmation; matching confirmation produces one notice per side.
    {
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
        CHECK(ah::autosave::g_by_why[1] == 0);

        ah::g_now = 9.0;
        CHECK(ah::save_world("game1/planet.spo"));
        CHECK(ah::autosave::g_clock.confirmed == 1);
        CHECK(ah::g_host_notices.size() == 1 && ah::g_host_notices[0] == "Autosave completed");
        CHECK(ah::g_peer_notices.size() == 1 && ah::g_peer_notices[0] == "Autosave completed");
        CHECK(ah::autosave::g_by_why[1] == 1);

        // Further ticks produce no duplicate notice.
        ah::g_now = 10.0;
        ah::autosave::tick();
        CHECK(ah::g_host_notices.size() == 1 && ah::g_peer_notices.size() == 1);
    }

    // 3. Expired post (no confirmation within kConfirm = 30 s) produces zero notices, increments lost,
    //    rejects a late save after timeout, and retries cleanly after kRearm.
    {
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now = 38.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.lost == 0 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now = 39.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.lost == 1 && ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // A late save arriving after timeout must NOT emit an autosave completion notice.
        ah::g_now = 40.0;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::Autosave));
        CHECK(ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // Re-arm a new milestone after timeout and verify retry posts cleanly and confirms once.
        ah::g_now = 41.0;
        ah::autosave::milestone("retry_after_timeout");
        ah::g_now = 39.0 + autosave::kRearm;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 2 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now += 1.0;
        CHECK(ah::save_world("game1/planet.spo"));
        CHECK(ah::autosave::g_clock.confirmed == 1);
        CHECK(ah::g_host_notices.size() == 1 && ah::g_peer_notices.size() == 1);
    }

    // 4. Snapshot and scenario saves cannot complete an outstanding autosave request.
    {
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now = 9.0;
        CHECK(!ah::save_world("", "snapshot.spo", false, false, ah::SaveKind::Manual));
        CHECK(!ah::save_world("game1/planet.spo", "planet.spo", false, true, ah::SaveKind::Manual));
        CHECK(ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // Matching campaign write afterwards still completes the request once.
        ah::g_now = 9.5;
        CHECK(ah::save_world("game1/planet.spo"));
        CHECK(ah::autosave::g_clock.confirmed == 1);
        CHECK(ah::g_host_notices.size() == 1 && ah::g_peer_notices.size() == 1);
    }

    // 5. Save for another slot (same planet name) cannot complete an outstanding autosave request.
    {
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now = 9.0;
        CHECK(ah::save_world("game2/planet.spo"));
        CHECK(ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
    }

    // 6. Manual save and world-share save cannot complete an outstanding autosave request, while
    //    preserving manual-save timer semantics (both idle and while a post is in flight).
    {
        start_world_a();
        ah::g_now = 500.0;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::Manual));
        CHECK(ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
        CHECK(ah::autosave::g_clock.due(1099.0).empty());
        CHECK(ah::autosave::g_clock.due(1100.0) == "timer");
    }
    {
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.posted == 1 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // Manual save and world-share save on the SAME slot must NOT complete the outstanding autosave.
        ah::g_now = 9.0;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::Manual));
        CHECK(ah::autosave::g_clock.confirmed == 0 && ah::autosave::g_clock.has_posted());
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        ah::g_now = 9.5;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::WorldShare));
        CHECK(ah::autosave::g_clock.confirmed == 0 && ah::autosave::g_clock.has_posted());
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // Direct Save & Exit write before handler accepts the queued autosave also cannot confirm it.
        ah::g_now = 9.75;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::DirectExit));
        CHECK(ah::autosave::g_clock.confirmed == 0 && ah::autosave::g_clock.has_posted());
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());

        // If the queued autosave never confirms, it times out silently while timer runs from manual save (9.75).
        ah::g_now = 39.0;
        ah::autosave::tick();
        CHECK(ah::autosave::g_clock.lost == 1 && ah::autosave::g_clock.confirmed == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
        CHECK(ah::autosave::g_clock.due(609.0).empty());
        CHECK(ah::autosave::g_clock.due(610.0) == "timer");
    }
    {
        // Adjacent control: manual save during in-flight autosave leaves request open; matching autosave write
        // arriving right after still confirms once.
        start_world_a();
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        ah::g_now = 9.0;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::Manual));
        CHECK(ah::autosave::g_clock.confirmed == 0 && ah::g_host_notices.empty() && ah::g_peer_notices.empty());
        ah::g_now = 10.0;
        CHECK(ah::save_world("game1/planet.spo", "planet.spo", false, false, ah::SaveKind::Autosave));
        CHECK(ah::autosave::g_clock.confirmed == 1);
        CHECK(ah::g_host_notices.size() == 1 && ah::g_peer_notices.size() == 1);
    }

    // 7. Deferred outside-frame task does not post a save if the active world switched before try_task runs.
    {
        start_world_a();
        ah::g_defer_outside_frame = true;
        ah::g_now = 2.0;
        ah::autosave::milestone("test");
        ah::g_now = 8.0;
        ah::autosave::tick();
        CHECK(ah::g_outside_tasks.size() == 1 && ah::g_save_game_calls == 0);
        // Switch world to B before the deferred task runs.
        ah::g_now = 8.5;
        ah::tick_world("game2/planet.spo");
        auto task = ah::g_outside_tasks.back();
        ah::g_outside_tasks.pop_back();
        task.first(task.second);
        CHECK(ah::g_save_game_calls == 0 && ah::autosave::g_clock.posted == 0);
        CHECK(ah::g_host_notices.empty() && ah::g_peer_notices.empty());
    }

    // 8. SaveReqTracker correlation invariants: dropped post, manual overwrite, share post, and trailing manual save.
    {
        world::SaveReqTracker tr;
        uint64_t popped = 99;
        // Manual save with empty queue never sets active_req or confirmed_req.
        CHECK(!tr.on_handler(1000, false, popped) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 0);

        // Autosave req=1 posted and dropped by SaveGame_MessageHandler -> never becomes active_req.
        tr.on_posted(1, 2000, true);
        CHECK(tr.on_handler(2050, true, popped) && popped == 1 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 0);

        // Autosave req=2 accepted by handler, then superseded by a manual save before SaveGame runs.
        tr.on_posted(2, 3000, true);
        CHECK(tr.on_handler(3050, false, popped) && popped == 2 && tr.active_req == 2);
        CHECK(!tr.on_handler(3200, false, popped) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 0);

        // World-share post (req=0) followed by on_host_save does not confirm an autosave.
        tr.on_posted(0, 4000, true);
        CHECK(tr.on_handler(4050, false, popped) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 0);

        // Autosave req=3 accepted and confirmed; a subsequent manual save preserves confirmed_req == 3.
        tr.on_posted(3, 5000, true);
        CHECK(tr.on_handler(5050, false, popped) && popped == 3 && tr.active_req == 3);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 3 && tr.active_req == 0);
        CHECK(!tr.on_handler(5500, false, popped) && popped == 0 && tr.active_req == 0);
        tr.on_host_save();
        CHECK(tr.confirmed_req == 3);
    }
}

// Exercise the actual production pending_shares_tick() from mods/coop/world.cpp with world_rx::Transfer.
namespace world_pending_harness {
static uint64_t g_now_ms = 50000;
static uint64_t GetTickCount64() { return g_now_ms; }
struct HostStub {
    double time_seconds() const { return (double)g_now_ms / 1000.0; }
    void log(int, int, const char*, ...) const {}
};
static HostStub g_host_stub;
static const HostStub* H = &g_host_stub;
static constexpr int M = 0, SK_INFO = 1, SK_WARN = 2;

namespace modes {
static constexpr uint32_t kSpace = 5, kScenario = 6, kTribe = 3;
static uint32_t current_world() { return 22; }
static const char* mode_name(uint32_t) { return "Tribe"; }
} // namespace modes
namespace game {
static uint32_t g_mode = modes::kTribe;
static uint32_t mode_id() { return g_mode; }
} // namespace game
namespace i18n {
static const char* tr(const char* s) { return s; }
} // namespace i18n

static bool g_one_save_fix = true;
static bool g_share_fresh_fix = true;
static bool g_respawn_fix = true;
static bool g_share_settle_fix = true;
static bool g_adventure_fix = true;
static bool g_reload_due = true;
static bool g_reload_shared = false;
static bool g_reload_any_fix = true;
static constexpr uint64_t kFreshGapMs = 2000;
static constexpr double kShareSettle = 2.0;
static double g_share_settled_since = 1.0;
static unsigned g_fresh_waits = 0, g_dead_waits = 0, g_pause_share_waits = 0, g_settle_waits = 0;
static unsigned g_share_saves = 0, g_planet_saves = 0, g_stale_saves = 0;
static unsigned g_share_retry_ms = 2000;
static int g_land_after_ms = -1;
static uint64_t g_land_at = 0, g_dead_told = 0, g_box_seen_at = 0, g_saved_at = 0, g_planet_write_at = 0;
static uint64_t g_saved_base = 0;
struct FileTimeStub {
    uint32_t dwLowDateTime = 0;
    uint32_t dwHighDateTime = 0;
};
static FileTimeStub g_saved_ft{};
static uint64_t g_disk_newest = 0;
static std::string g_disk_payload;
static bool g_slot_empty = false;
static bool g_slot_missing = false;
static int g_reloads = 0;
static int g_share_now_calls = 0;
static std::vector<std::string> g_feeds;
static std::map<uint8_t, std::vector<std::string>> g_guest_loaded;
struct FailedRec {
    uint8_t peer = 0;
    uint32_t tag = 0;
    bool planet_missing = false;
};
static std::vector<FailedRec> g_failed_calls;

static bool host_dead_now() { return false; }
static bool in_stage(uint32_t) { return true; }
static bool is_stage_mode(uint32_t) { return true; }
static const char* share_pause_block_reason() { return nullptr; }
static bool (*g_playing)() = []() { return true; };
static std::function<void(const std::string&)> g_feed = [](const std::string& s) { g_feeds.push_back(s); };
static std::wstring current_slot(std::string& planet, bool& missing)
{
    planet = "planet.spo";
    missing = g_slot_missing;
    return g_slot_empty ? L"" : L"current";
}
static uint64_t newest_write(const std::wstring&) { return g_disk_newest; }
static bool save_game(std::string&, uint64_t = 0)
{
    uint64_t stamp = g_now_ms * 10000ull;
    g_saved_ft.dwLowDateTime = (uint32_t)stamp;
    g_saved_ft.dwHighDateTime = (uint32_t)(stamp >> 32);
    g_saved_base = g_slot_empty ? 0 : g_disk_newest;
    g_saved_at = g_now_ms;
    g_box_seen_at = 0;
    return true;
}
static bool share_now(uint8_t peer, std::string&)
{
    g_share_now_calls++;
    // Run the shared payload through the real portable guest receiver (world_rx::Transfer).
    const std::string bytes_out = g_disk_payload;
    uint32_t wid = 0x1000u + (uint32_t)bytes_out.size();
    for (unsigned char c : bytes_out)
        wid = wid * 33u + c;
    net::Writer ow, fw, cw, dw;
    net::WorldOffer off{wid, (uint32_t)bytes_out.size(), 1, "planet"};
    off.write(ow);
    net::WorldFile wf{0, (uint32_t)bytes_out.size(), "planet.spo"};
    wf.write(fw);
    net::WorldChunk ch;
    ch.index = 0;
    ch.offset = 0;
    ch.data.assign(bytes_out.begin(), bytes_out.end());
    ch.write(cw);
    world_resume::WorldDone{wid, false, 0}.write(dw);

    world_rx::Transfer rx;
    net::Reader r_off(ow.data.data(), ow.data.size());
    net::Reader r_file(fw.data.data(), fw.data.size());
    net::Reader r_chunk(cw.data.data(), cw.data.size());
    net::Reader r_done(dw.data.data(), dw.data.size());
    net::WorldFile got_f;
    net::WorldChunk got_c;
    world_resume::WorldDone got_d;
    bool ok = rx.begin(r_off, g_now_ms) && got_f.read(r_file) && rx.add_file(got_f, true) && got_c.read(r_chunk) &&
              rx.append(got_c) && rx.read_done(r_done, got_d) && rx.complete();
    CHECK(ok);
    if (ok) {
        const auto& d = rx.files.at(0).data;
        g_guest_loaded[peer].emplace_back(d.begin(), d.end());
    }
    return true;
}
static void host_reload_now()
{
    g_reloads++;
    g_reload_due = false;
    g_reload_shared = false;
}

#define WORLD_PENDING_TEST_ONLY
#include "world.cpp"
#undef WORLD_PENDING_TEST_ONLY

static void reset_case(uint64_t initial_newest = 100000000ull)
{
    g_now_ms = 50000;
    game::g_mode = modes::kTribe;
    g_one_save_fix = true;
    g_share_fresh_fix = true;
    g_respawn_fix = true;
    g_share_settle_fix = true;
    g_adventure_fix = true;
    g_reload_due = true;
    g_reload_shared = false;
    g_reload_any_fix = true;
    g_share_settled_since = 1.0;
    g_fresh_waits = g_dead_waits = g_pause_share_waits = g_settle_waits = 0;
    g_share_saves = g_planet_saves = g_stale_saves = 0;
    g_land_after_ms = -1;
    g_land_at = g_dead_told = g_box_seen_at = g_saved_at = g_planet_write_at = g_saved_base = 0;
    g_saved_ft = {};
    g_disk_newest = initial_newest;
    g_disk_payload = "PLANET-V1-OLD";
    g_slot_empty = false;
    g_slot_missing = false;
    g_planet_missing = false;
    g_reloads = 0;
    g_share_now_calls = 0;
    g_feeds.clear();
    g_guest_loaded.clear();
    g_failed_calls.clear();
    g_peer_last_share.clear();
    g_pending.clear();
    g_share_failed = [](uint8_t peer, uint32_t tag, bool miss) {
        g_failed_calls.push_back({peer, tag, miss});
    };
}
} // namespace world_pending_harness

// BUG-2169: Repeated unconfirmed share saves must require proof of a fresh write on the final attempt too,
// never send unchanged old v1 bytes, never mark the peer synchronized, and never trigger a host reload on failure.
static void test_share_save_freshness_final_retry_bug2169()
{
    printf("share save freshness on final retry (BUG-2169)\n");
    namespace wh = world_pending_harness;

    auto run_single = [&](int write_on_try, bool with_box, bool zero_mtime = false) {
        wh::reset_case(zero_mtime ? 0ull : 100000000ull);
        wh::PendingShare ps{1, 0, true};
        ps.tag = 710;
        ps.asked = wh::g_now_ms;
        wh::g_pending.push_back(ps);
        while (wh::g_now_ms < 120000 && !wh::g_pending.empty()) {
            if (write_on_try > 0 && (int)wh::g_share_saves == write_on_try && wh::g_now_ms == wh::g_saved_at + 1000) {
                wh::g_disk_newest = wh::g_now_ms * 10000ull;
                wh::g_disk_payload = "PLANET-V2-FRESH";
                if (with_box)
                    wh::g_box_seen_at = wh::g_now_ms;
            }
            wh::pending_shares_tick();
            wh::g_now_ms += 100;
        }
        CHECK(wh::g_pending.empty());
    };

    // 1. Primary P0 regression: unchanged v1 through all 4 posts -> 0 shares, 0 old bytes loaded,
    //    peer NOT marked synced, 1 failure callback, 0 host reloads!
    run_single(-1, false, false);
    CHECK(wh::g_share_saves == 4);
    CHECK(wh::g_stale_saves == 4);
    CHECK(wh::g_share_now_calls == 0);
    CHECK(wh::g_guest_loaded[1].empty());
    CHECK(wh::g_peer_last_share.empty());
    CHECK(wh::g_failed_calls.size() == 1 && wh::g_failed_calls[0].peer == 1 && wh::g_failed_calls[0].tag == 710 &&
          !wh::g_failed_calls[0].planet_missing);
    CHECK(wh::g_reloads == 0 && wh::g_reload_due && !wh::g_reload_shared);
    CHECK(!wh::g_feeds.empty());

    // 2. Unwritable / zero newest_write through all 4 posts -> also fails cleanly without sending v1 or reloading.
    run_single(-1, false, true);
    CHECK(wh::g_share_saves == 4 && wh::g_stale_saves == 4);
    CHECK(wh::g_share_now_calls == 0 && wh::g_guest_loaded[1].empty());
    CHECK(wh::g_peer_last_share.empty() && wh::g_failed_calls.size() == 1 && wh::g_reloads == 0);

    // 3. Final-attempt recovery control: v2 confirmed ONLY on attempt 4 (no box) -> guest loads v2 ONCE!
    run_single(4, false, false);
    CHECK(wh::g_share_saves == 4 && wh::g_stale_saves == 3);
    CHECK(wh::g_share_now_calls == 1);
    CHECK(wh::g_guest_loaded[1].size() == 1 && wh::g_guest_loaded[1][0] == "PLANET-V2-FRESH");
    CHECK(wh::g_peer_last_share.count(1) == 1);
    CHECK(wh::g_failed_calls.empty());
    CHECK(wh::g_reloads == 1 && !wh::g_reload_due);

    // 4. Adjacent controls: v2 written on attempt 1 with box (~2.5 s), attempt 1 without box (~10 s), attempt 3 without box.
    run_single(1, true, false);
    CHECK(wh::g_share_saves == 1 && wh::g_stale_saves == 0 && wh::g_share_now_calls == 1);
    CHECK(wh::g_guest_loaded[1].size() == 1 && wh::g_guest_loaded[1][0] == "PLANET-V2-FRESH");
    CHECK(wh::g_reloads == 1 && wh::g_failed_calls.empty());

    run_single(1, false, false);
    CHECK(wh::g_share_saves == 1 && wh::g_stale_saves == 0 && wh::g_share_now_calls == 1);
    CHECK(wh::g_guest_loaded[1].size() == 1 && wh::g_guest_loaded[1][0] == "PLANET-V2-FRESH");
    CHECK(wh::g_reloads == 1 && wh::g_failed_calls.empty());

    run_single(3, false, false);
    CHECK(wh::g_share_saves == 3 && wh::g_stale_saves == 2 && wh::g_share_now_calls == 1);
    CHECK(wh::g_guest_loaded[1].size() == 1 && wh::g_guest_loaded[1][0] == "PLANET-V2-FRESH");
    CHECK(wh::g_reloads == 1 && wh::g_failed_calls.empty());

    // 5. Adjacent control (BUG-1505 preservation): peer 1 receives fresh v2; peer 2 asked later fails stale after 4 posts.
    //    Peer 1 loads v2, peer 2 gets 0 old bytes and fails, and host_reload_now runs once for peer 1.
    wh::reset_case(100000000ull);
    {
        wh::PendingShare p1{1, 0, true};
        p1.tag = 711;
        p1.asked = wh::g_now_ms;
        wh::g_pending.push_back(p1);
        bool added_p2 = false;
        while (wh::g_now_ms < 160000 && (!wh::g_pending.empty() || !added_p2)) {
            if (wh::g_share_saves == 1 && wh::g_now_ms == wh::g_saved_at + 1000) {
                wh::g_disk_newest = wh::g_now_ms * 10000ull;
                wh::g_disk_payload = "PLANET-V2-FRESH";
                wh::g_box_seen_at = wh::g_now_ms;
            }
            if (!added_p2 && wh::g_share_saves == 1 && wh::g_now_ms == wh::g_saved_at + 1500) {
                wh::PendingShare p2{2, 0, true};
                p2.tag = 712;
                p2.asked = wh::g_now_ms; // asked after p1's save -> waits for its own save (BUG-1294)
                wh::g_pending.push_back(p2);
                added_p2 = true;
            }
            wh::pending_shares_tick();
            wh::g_now_ms += 100;
        }
        CHECK(wh::g_pending.empty());
        CHECK(wh::g_guest_loaded[1].size() == 1 && wh::g_guest_loaded[1][0] == "PLANET-V2-FRESH");
        CHECK(wh::g_guest_loaded[2].empty());
        CHECK(wh::g_peer_last_share.count(1) == 1 && wh::g_peer_last_share.count(2) == 0);
        CHECK(wh::g_failed_calls.size() == 1 && wh::g_failed_calls[0].peer == 2 && wh::g_failed_calls[0].tag == 712);
        CHECK(wh::g_reloads == 1);
    }
}

// BUG-2170: Unchanged collection writes and offline owner markers must not refresh `seen`,
// and marker collection at the 64-player boundary must prune oldest offline entries once without
// discarding unrelated features or evicting an active player in either key order.
static void test_activity_vs_collection_bug2170()
{
    printf("activity vs collection and staged prune (BUG-2170)\n");
    using namespace pstore;
    auto make_key = [](int n) {
        char b[32];
        snprintf(b, sizeof b, "s:%016x", n);
        return std::string(b);
    };

    // 1. Unchanged put / put_checked and offline mark_owners preserve original `seen`.
    {
        Store s;
        s.reset("game0/seen.spo");
        const std::string k1 = make_key(1);
        const std::string k2 = make_key(2);
        CHECK(s.put(k1, "Alice", "progress", 1, {1, 2, 3}, 100));
        CHECK(s.players.at(k1).seen == 100);
        CHECK(s.put_checked(k1, "", "progress", 1, {1, 2, 3}, 500) == Store::PutStatus::Unchanged);
        CHECK(s.players.at(k1).seen == 100);
        CHECK(s.put(k2, "Bob", "civ.owner", 1, {1}, 120));
        CHECK(s.players.at(k2).seen == 120);
        CHECK(!s.mark_owners("civ.owner", {{k2, ""}}, 600));
        CHECK(s.players.at(k2).seen == 120);
        // Adding a new marker for an existing offline player also preserves its historical `seen`.
        CHECK(s.mark_owners("tribe.owner", {{k1, ""}}, 700));
        CHECK(s.players.at(k1).seen == 100);
    }

    // 2. mark_owners at the 64-player cap (63 offline + host + 1 new active owner sorting first or last):
    //    must keep the active owner, evict only the oldest offline owner, keep all 62 surviving "other" records,
    //    and never refresh offline `seen`.
    for (const std::string& active_k : {std::string("s:0000000000000001"), std::string("s:fffffffffffffffe")}) {
        for (bool reverse_ages : {false, true}) {
            Store s;
            s.reset("game0/cap.spo");
            CHECK(s.put("host", "Host", "progress", 1, {9}, 50));
            std::map<std::string, std::string> owners;
            std::map<std::string, int64_t> orig_seen;
            for (int i = 1; i <= 63; i++) {
                std::string k = make_key(100 + i);
                int64_t t = reverse_ages ? (100 + 64 - i) : (100 + i);
                CHECK(s.put(k, "Off" + std::to_string(i), "other", 1, {(uint8_t)i}, t));
                CHECK(s.put(k, "Off" + std::to_string(i), "civ.owner", 1, {1}, t));
                owners[k] = "";
                orig_seen[k] = t;
            }
            owners[active_k] = "Active";
            CHECK(s.mark_owners("civ.owner", owners, 200));

            Store parsed;
            CHECK(parsed.parse(s.text(), "game0/cap.spo") == Parsed::Ok);
            CHECK(parsed.players.size() == kMaxPlayers);
            CHECK(parsed.players.count("host") == 1);
            CHECK(parsed.get(active_k, "civ.owner") != nullptr);
            CHECK(parsed.players.count(active_k) == 1 && parsed.players.at(active_k).seen == 200);
            const std::string oldest_k = make_key(100 + (reverse_ages ? 63 : 1));
            CHECK(parsed.players.count(oldest_k) == 0);
            CHECK(parsed.keys_with("other").size() == 62);
            for (const auto& [k, t] : orig_seen) {
                if (k == oldest_k)
                    continue;
                CHECK(parsed.players.count(k) == 1 && parsed.players.at(k).seen == t);
            }
        }
    }

    // 3. Staged multi-feature CollectScope protects a connected-but-unchanged oldest player so the
    //    oldest eligible OFFLINE player is evicted instead, even when `now` lags behind historical `seen`.
    {
        Store s;
        s.reset("game0/staged.spo");
        CHECK(s.put("host", "Host", "progress", 1, {9}, 50));
        const std::string conn_oldest = make_key(101);
        const std::string off_oldest = make_key(102);
        const std::string active_new = make_key(1);
        for (int i = 1; i <= 63; i++) {
            std::string k = make_key(100 + i);
            int64_t t = 100 + i;
            CHECK(s.put(k, "P" + std::to_string(i), "other", 1, {(uint8_t)i}, t));
            CHECK(s.put(k, "P" + std::to_string(i), "civ.owner", 1, {1}, t));
        }
        {
            Store::CollectScope scope(s);
            s.protect_player("host");
            s.protect_player(conn_oldest);
            s.protect_player(active_new);
            CHECK(s.put(active_new, "New", "progress", 1, {42}, 40));
            // Second feature writes markers for all 63 historical + active_new in the same staged pass.
            std::map<std::string, std::string> owners;
            for (int i = 1; i <= 63; i++)
                owners[make_key(100 + i)] = (i == 1) ? "P1" : "";
            owners[active_new] = "New";
            s.mark_owners("civ.owner", owners, 40);
            // Only connected players receive activity touch.
            s.touch(conn_oldest, "P1", 40);
            s.touch(active_new, "New", 40);
        }
        CHECK(s.players.size() == kMaxPlayers);
        CHECK(s.players.count(conn_oldest) == 1 && s.get(conn_oldest, "other") != nullptr);
        CHECK(s.players.count(active_new) == 1 && s.get(active_new, "progress") != nullptr);
        CHECK(s.players.count(off_oldest) == 0);
        CHECK(s.keys_with("other").size() == 62);
        CHECK(s.was_pruned(off_oldest));

        // 4. Subsequent save with offline book still holding off_oldest must NOT resurrect off_oldest
        // with a fresh `seen` timestamp or evict active_new / surviving offline entries.
        {
            Store::CollectScope scope(s);
            for (int i = 1; i <= 63; i++) {
                std::string k = make_key(100 + i);
                if (s.was_pruned(k))
                    continue;
                s.put(k, "", "civ.wallet", 1, bytes({1, 2}), 500, /*drop_empty=*/false, /*touch_seen=*/(i == 1));
            }
            s.put(active_new, "New", "civ.wallet", 1, bytes({3, 4}), 500, /*drop_empty=*/false, /*touch_seen=*/true);
        }
        CHECK(s.players.size() == kMaxPlayers);
        CHECK(s.players.count(off_oldest) == 0);
        CHECK(s.players.count(active_new) == 1 && s.players.at(active_new).seen == 500);
        CHECK(s.players.count(make_key(103)) == 1 && s.players.at(make_key(103)).seen == 103);
    }
}

// BUG-2233: put_world_checked distinguishes Changed, Unchanged, Invalid, and TooLarge,
// and fail_collection aborts StoreHost::after_save atomically with full snapshot rollback.
static void test_world_write_status_and_abort_bug2233()
{
    printf("world write status and collection abort (BUG-2233)\n");
    using namespace pstore;

    // 1. put_world_checked status discrimination
    {
        Store s;
        s.reset("game0/wchk.spo");
        CHECK(s.put_world_checked("BAD NAME", 1, {1}) == Store::PutStatus::Invalid);
        CHECK(s.put_world_checked("creature.rivals", 2, std::vector<uint8_t>(kMaxRecordBytes + 1, 0xAA)) ==
              Store::PutStatus::TooLarge);
        CHECK(s.get_world("creature.rivals") == nullptr);
        CHECK(s.put_world_checked("creature.rivals", 2, {1, 2, 3}) == Store::PutStatus::Changed);
        CHECK(s.put_world_checked("creature.rivals", 2, {1, 2, 3}) == Store::PutStatus::Unchanged);
        CHECK(s.put_world_checked("creature.rivals", 2, std::vector<uint8_t>(kMaxRecordBytes + 1, 0xBB)) ==
              Store::PutStatus::TooLarge);
        // Rejected write leaves prior valid world record intact.
        CHECK(s.get_world("creature.rivals") && s.get_world("creature.rivals")->data == bytes({1, 2, 3}));
    }

    // 2. StoreHost::after_save aborts and rolls back earlier mutations + markers when collection fails.
    {
        const std::string slot = "game1/abort.spo";
        const std::string old_k = stable_key(7, "t:old");
        const std::string new_k = stable_key(7, "t:new");
        std::string disk_text;
        StoreHost h;
        auto noop = [](auto&&...) {};
        auto read_fn = [&](const std::string&, std::string& out) {
            if (disk_text.empty())
                return Got::Missing;
            out = disk_text;
            return Got::Text;
        };
        auto write_fn = [&]() {
            std::string enc;
            auto prep = h.prepare_write(false, !disk_text.empty(), 100, enc);
            if (prep != StoreHost::WritePrep::Ready)
                return false;
            return h.write_sync(enc, [&](const std::string&, const std::string& data) {
                disk_text = data;
                h.writes++;
                return true;
            });
        };

        // Initial valid save with old_k record + world record + marker.
        CHECK(h.after_save(
            slot, "abort.spo", false, false, 10.0, true, read_fn, noop, noop, noop, noop, []() {},
            [&]() {
                CHECK(h.cur.put_world_checked("creature.rivals", 2, {7, 8}) == Store::PutStatus::Changed);
                CHECK(h.cur.mark_owners("creature.rivals.owner", {{old_k, "Old"}}, 10));
            },
            write_fn));
        const std::string baseline_disk = disk_text;
        const uint32_t baseline_writes = h.writes;

        // Second save: earlier feature mutates a marker/record, then a world write is TooLarge and fails collection.
        CHECK(!h.after_save(
            slot, "abort.spo", false, false, 20.0, true, read_fn, noop, noop, noop, noop, []() {},
            [&]() {
                h.cur.put(new_k, "New", "other", 1, {9}, 20);
                auto st = h.cur.put_world_checked("creature.rivals", 2, std::vector<uint8_t>(kMaxRecordBytes + 1, 0xCC));
                CHECK(st == Store::PutStatus::TooLarge);
                h.cur.fail_collection("oversized creature.rivals");
            },
            write_fn));

        CHECK(disk_text == baseline_disk);
        CHECK(h.writes == baseline_writes && h.write_fails == 1);
        CHECK(!h.cur.collection_failed()); // rolled back to clean previous snapshot
        CHECK(h.cur.get(new_k, "other") == nullptr);
        CHECK(h.cur.get(new_k, "creature.rivals.owner") == nullptr);
        CHECK(h.cur.get(old_k, "creature.rivals.owner") != nullptr);
        CHECK(h.cur.get_world("creature.rivals")->data == bytes({7, 8}));
    }
}

// BUG-2140: Adoption must separate candidate discovery, staged adoption, synchronous persistence, and publication
// so neither ordinary nor legacy adoption reports success, mutates live roles, or consumes the source on failure,
// and a single retry once the fault clears commits and persists across restart.
static void test_adoption_atomic_commit_and_retry_bug2140()
{
    printf("adoption atomic commit and retry (BUG-2140)\n");
    using namespace store;

    static std::string g_live_role_owner;
    static unsigned g_role_adopts = 0;
    static bool g_inject_collect_fail = false;

    struct ScopedRoleFeature {
        ScopedRoleFeature()
        {
            features().push_back({"tribe.owners",
                [](Store& s, int64_t) {
                    if (g_inject_collect_fail) {
                        s.fail_collection("injected collection refusal");
                        return;
                    }
                    if (!g_live_role_owner.empty()) {
                        pstore::Out o;
                        claims::put_spots(o, {{10.0f, 0.0f, 0.0f, g_live_role_owner, 1}});
                        s.put_world("tribe.owners", 1, o.d);
                    }
                },
                [](const std::string& from, const std::string& to) {
                    if (g_live_role_owner == from) {
                        g_live_role_owner = to;
                        g_role_adopts++;
                    }
                },
                nullptr});
        }
        ~ScopedRoleFeature() { features().pop_back(); }
    } role_guard;

    const std::string slot = "game0/adopt2140.spo";
    const std::string src = pstore::stable_key(99, "t:ffff");
    const std::string src2 = pstore::stable_key(99, "t:eeee");
    const std::string dst = key_of(1);
    const std::string legacy_blob =
        "cfg 1 1 1 1 1 300 3 1\nchr name:A 150\nhisk 4 1 name:A 150 Galaxy Core\ncore name:A 1\n";

    auto flush_if_pending = [&]() {
        pstore::StoreHost::PendingWrite pending;
        if (g_host.take_pending_checked(pending))
            g_disk_files[file_of(pending.world, true)] = pending.text;
    };
    auto read_disk = [&](Store& out) -> bool {
        auto it = g_disk_files.find(file_of(slot, false));
        return it != g_disk_files.end() && out.parse(it->second, slot) == Parsed::Ok;
    };
    auto pad_to_exact_limit = [&]() {
        for (int i = 0; i < 16; ++i)
            CHECK(g_host.cur.put_world("pad" + std::to_string(i), 1, std::vector<uint8_t>(pstore::kMaxRecordBytes, 0x5Au)));
        std::string txt = g_host.cur.text();
        CHECK(txt.size() > pstore::kMaxFileBytes);
        size_t extra = txt.size() - pstore::kMaxFileBytes;
        auto& last = g_host.cur.wrecs.at("pad15").data;
        CHECK(last.size() > (extra + 1) / 2);
        last.resize(last.size() - (extra + 1) / 2);
        std::string exact;
        CHECK(g_host.cur.encode_checked(exact) && exact.size() == pstore::kMaxFileBytes);
    };
    auto seed_case = [&](bool legacy, bool exact_limit) {
        g_use_store_host_write = true;
        g_test_is_client = false;
        g_test_in_scenario = false;
        g_fail_profile_lookup = false;
        g_fail_disk_read = false;
        g_fail_disk_commit = false;
        g_inject_collect_fail = false;
        g_disk_files.clear();
        g_host = {};
        g_host.open = true;
        g_host.serial = 1;
        g_host.cur.reset(slot);
        g_host.cur.saved = now_unix();
        session.roster = {{0, "Host", ""}, {1, "NewPlayer", ""}};
        saved = {};
        live = {};
        g_adopted = 0;
        g_cb_opened = g_cb_save = g_cb_adopt = g_cb_collect = 0;
        g_role_adopts = 0;
        g_live_role_owner = legacy ? "" : src;
        g_out_text.clear();

        if (legacy) {
            CHECK(saved.decode({legacy_blob.begin(), legacy_blob.end()}));
            live.history = saved.history;
        } else {
            CHECK(g_host.cur.put(src, "A", "space.badges", 1, {7}, 20));
        }
        collect();
        if (exact_limit)
            pad_to_exact_limit();
        std::string initial;
        CHECK(g_host.cur.encode_checked(initial));
        g_disk_files[file_of(slot, true)] = initial;
        return initial;
    };
    auto owns_store = [&](const Store& obj, bool legacy, bool dest) -> bool {
        if (!legacy)
            return obj.get(dest ? dst : src, "space.badges") != nullptr;
        const auto* rec = obj.get_world("rivals.state");
        rivals::PersistedWorld data;
        return rec && data.decode(rec->data) && data.has_owner(dest ? dst : "name:A");
    };
    auto claims_owner = [&](const Store& obj) -> std::string {
        const auto* rec = obj.get_world("tribe.owners");
        if (!rec)
            return "";
        pstore::In in(rec->data);
        std::vector<claims::Spot> spots;
        if (!claims::get_spots(in, spots) || spots.empty())
            return "";
        return spots[0].key;
    };

    // 1. Ambiguous keys: duplicate ordinary names, ordinary+legacy collision, and duplicate online target.
    {
        std::string old_disk = seed_case(false, false);
        CHECK(g_host.cur.put(src2, "A", "space.badges", 1, {8}, 21));
        std::string ambig_disk;
        CHECK(g_host.cur.encode_checked(ambig_disk));
        g_disk_files[file_of(slot, true)] = ambig_disk;
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "A"};
        CHECK(command(4, argv, nullptr, slot) != 0);
        CHECK(g_out_text.find("are NewPlayer's now") == std::string::npos);
        CHECK(g_adopted == 0 && g_cb_adopt == 0 && g_role_adopts == 0 && g_live_role_owner == src);
        CHECK(g_host.cur.get(src, "space.badges") != nullptr && g_host.cur.get(src2, "space.badges") != nullptr &&
              g_host.cur.get(dst, "space.badges") == nullptr);
        CHECK(g_disk_files.at(file_of(slot, false)) == ambig_disk);

        // Ordinary + legacy Rivals ambiguity must leave g_host.cur unpolluted by discovery.
        old_disk = seed_case(false, false);
        g_host.cur.erase_world("rivals.state");
        CHECK(g_host.cur.encode_checked(old_disk));
        g_disk_files[file_of(slot, true)] = old_disk;
        CHECK(saved.decode({legacy_blob.begin(), legacy_blob.end()}));
        live.history = saved.history;
        g_out_text.clear();
        CHECK(command(4, argv, nullptr, slot) != 0);
        CHECK(g_out_text.find("are NewPlayer's now") == std::string::npos);
        CHECK(g_adopted == 0 && g_cb_adopt == 0 && g_role_adopts == 0 && g_live_role_owner == src);
        CHECK(g_host.cur.get_world("rivals.state") == nullptr);
        CHECK(saved.has_owner("name:A") && !saved.has_owner(dst));
        CHECK(g_host.cur.get(src, "space.badges") != nullptr && g_host.cur.get(dst, "space.badges") == nullptr);
        CHECK(g_disk_files.at(file_of(slot, false)) == old_disk);

        // Duplicate online target name must refuse without side effects.
        session.roster = {{0, "Host", ""}, {1, "NewPlayer", ""}, {2, "NewPlayer", ""}};
        const char* leg_argv[] = {"coop.store", "adopt", "NewPlayer", "name:A"};
        CHECK(command(4, leg_argv, nullptr, slot) != 0);
        CHECK(g_adopted == 0 && g_cb_adopt == 0 && saved.has_owner("name:A"));
    }

    // 2. Write refusal at 8 MiB limit (ordinary + legacy), repeated attempts, then ONE retry after clearing fault.
    for (bool legacy : {false, true}) {
        const std::string old_disk = seed_case(legacy, true);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", legacy ? "name:A" : "A"};

        for (int attempt = 0; attempt < 3; ++attempt) {
            g_out_text.clear();
            int rc = command(4, argv, nullptr, slot);
            flush_if_pending();
            CHECK(rc != 0);
            CHECK(g_out_text.find("are NewPlayer's now") == std::string::npos);
            CHECK(g_adopted == 0 && g_cb_adopt == 0 && g_role_adopts == 0);
            CHECK(g_disk_files.at(file_of(slot, false)) == old_disk);
            Store reloaded;
            CHECK(read_disk(reloaded) && owns_store(reloaded, legacy, false) && !owns_store(reloaded, legacy, true));
            if (legacy) {
                CHECK(saved.has_owner("name:A") && !saved.has_owner(dst));
                CHECK(live.history.at(0).player_key == "name:A");
            } else {
                CHECK(owns_store(g_host.cur, false, false) && !owns_store(g_host.cur, false, true));
                CHECK(g_live_role_owner == src && claims_owner(g_host.cur) == src);
            }
        }

        // Clear the 8 MiB fault and verify a SINGLE retry commits and survives restart.
        auto& pad = g_host.cur.wrecs.at("pad15").data;
        pad.resize(pad.size() - 128);
        g_out_text.clear();
        CHECK(command(4, argv, nullptr, slot) == 0);
        CHECK(!g_host.pending.active);
        CHECK(g_out_text.find("are NewPlayer's now") != std::string::npos);
        CHECK(g_adopted == 1 && g_cb_adopt == 1);
        Store restarted;
        CHECK(read_disk(restarted) && owns_store(restarted, legacy, true) && !owns_store(restarted, legacy, false));
        if (legacy) {
            CHECK(saved.has_owner(dst) && !saved.has_owner("name:A") && live.history.at(0).player_key == dst);
        } else {
            CHECK(g_role_adopts == 1 && g_live_role_owner == dst && claims_owner(restarted) == dst);
            CHECK(restarted.get(dst, "space.badges") && restarted.get(dst, "space.badges")->data == bytes({7}));
        }
        // Repeated command AFTER success must fail cleanly without altering state.
        const std::string committed_disk = g_disk_files.at(file_of(slot, false));
        g_out_text.clear();
        CHECK(command(4, argv, nullptr, slot) != 0);
        CHECK(g_adopted == 1 && g_cb_adopt == 1 && g_disk_files.at(file_of(slot, false)) == committed_disk);
    }

    // 3. Late synchronous disk replacement failure (small store, ordinary + legacy), repeated attempts, then retry.
    for (bool legacy : {false, true}) {
        const std::string old_disk = seed_case(legacy, false);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", legacy ? "name:A" : "A"};
        g_fail_disk_commit = true;

        for (int attempt = 0; attempt < 2; ++attempt) {
            g_out_text.clear();
            int rc = command(4, argv, nullptr, slot);
            flush_if_pending();
            CHECK(rc != 0);
            CHECK(g_out_text.find("are NewPlayer's now") == std::string::npos);
            CHECK(g_adopted == 0 && g_cb_adopt == 0 && g_role_adopts == 0);
            CHECK(g_disk_files.at(file_of(slot, false)) == old_disk);
            if (legacy) {
                CHECK(saved.has_owner("name:A") && !saved.has_owner(dst) && live.history.at(0).player_key == "name:A");
            } else {
                CHECK(owns_store(g_host.cur, false, false) && !owns_store(g_host.cur, false, true));
                CHECK(g_live_role_owner == src && claims_owner(g_host.cur) == src);
            }
        }

        g_fail_disk_commit = false;
        g_out_text.clear();
        CHECK(command(4, argv, nullptr, slot) == 0);
        CHECK(!g_host.pending.active);
        CHECK(g_adopted == 1 && g_cb_adopt == 1);
        Store restarted;
        CHECK(read_disk(restarted) && owns_store(restarted, legacy, true) && !owns_store(restarted, legacy, false));
        if (!legacy)
            CHECK(g_role_adopts == 1 && g_live_role_owner == dst && claims_owner(restarted) == dst);
        else
            CHECK(saved.has_owner(dst) && !saved.has_owner("name:A"));
        CHECK(command(4, argv, nullptr, slot) != 0 && g_adopted == 1);
    }

    // 4. Write refusal via profile lookup failure and via feature collection failure (ordinary path) + retry.
    for (int mode = 0; mode < 2; ++mode) {
        const std::string old_disk = seed_case(false, false);
        const std::wstring disk_path = file_of(slot, false);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", "A"};
        if (mode == 0)
            g_fail_profile_lookup = true;
        else
            g_inject_collect_fail = true;
        g_out_text.clear();
        CHECK(command(4, argv, nullptr, slot) != 0);
        CHECK(g_out_text.find("are NewPlayer's now") == std::string::npos);
        CHECK(g_adopted == 0 && g_cb_adopt == 0 && g_role_adopts == 0 && g_live_role_owner == src);
        CHECK(owns_store(g_host.cur, false, false) && !owns_store(g_host.cur, false, true));
        CHECK(g_disk_files.at(disk_path) == old_disk);

        g_fail_profile_lookup = false;
        g_inject_collect_fail = false;
        CHECK(command(4, argv, nullptr, slot) == 0 && g_adopted == 1 && g_role_adopts == 1 && g_live_role_owner == dst);
        Store restarted;
        CHECK(read_disk(restarted) && owns_store(restarted, false, true) && claims_owner(restarted) == dst);
    }

    // 5. Adjacent controls: healthy small ordinary and legacy adoption succeed on the first try synchronously.
    for (bool legacy : {false, true}) {
        seed_case(legacy, false);
        const char* argv[] = {"coop.store", "adopt", "NewPlayer", legacy ? "name:A" : "A"};
        CHECK(command(4, argv, nullptr, slot) == 0 && !g_host.pending.active && g_adopted == 1 && g_cb_adopt == 1);
        Store restarted;
        CHECK(read_disk(restarted) && owns_store(restarted, legacy, true) && !owns_store(restarted, legacy, false));
        CHECK(command(4, argv, nullptr, slot) != 0 && g_adopted == 1);
    }

    g_use_store_host_write = false;
    g_fail_disk_commit = false;
    g_fail_profile_lookup = false;
    g_inject_collect_fail = false;
    g_live_role_owner.clear();
}

int main()
{
    test_unreadable();
    test_autosave();
    test_new_colonies();
    test_claims();
    test_keys();
    test_round_trip();
    test_bad_files();
    test_name_fallback();
    test_legacy_rivals_adoption();
    test_owner_markers();
    test_checked_limits();
    test_bounds();
    test_codec();
    test_kept_restore();
    test_token_month();
    test_rejoin_slot_damage();
    test_rejoin_transient_read();
    test_slot_binding_bug2127();
    test_atomic_limits_and_recovery_bug2123();
    test_profile_lookup_failure_bug2215();
    test_settings_read_failure_bug2153();
    test_rejoin_first_session_recovery_bug2135();
    test_command_slot_mismatch_bug2150();
    test_civ_wallet_save_slot_switch_bug2134();
    test_f9_save_time_slot_binding_bug2145();
    test_autosave_confirmed_completion_bug2144();
    test_share_save_freshness_final_retry_bug2169();
    test_activity_vs_collection_bug2170();
    test_world_write_status_and_abort_bug2233();
    test_adoption_atomic_commit_and_retry_bug2140();
    printf(g_fail ? "store_tests: %d FAILED\n" : "store_tests: all passed\n", g_fail);
    return g_fail ? 1 : 0;
}
