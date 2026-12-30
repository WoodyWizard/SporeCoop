// The per-player store on the host's disk (E1 of docs/plan-0.7.15.md, owner decision 13; BUG-1149): what belongs to
// each player of a world (a guest's Space colonies, badges and rank, Rivals budgets and relations, the owners of Civ
// cities and vehicles, the owners of Tribe members) kept next to the host's save, so that it survives "both quit, the
// host loads again, the guest joins again". docs/01-architecture.md#arch-player-store.
//
// Before, the shared world was the host's and saved, but "whose is it" lived only in the host's memory (space_kept.h
// KeptStore, civ.cpp owners_kept, tribe.cpp owners): a host restart lost it.
//
// * One file per world: the host's save slot folder and planet file ("game3/madas.spo", world::current_game_key's
//   last two parts), the file `<Spore>/Games-sporecoop-store/<slot>/<planet>.txt` beside the Games folder (never in the
//   slot: a world share sends every file of the slot to the guests, and the game reads the slot's files).
// * Per player: the player's stable key (stable_key(): a salted 64-bit digest of net::Session::player_key, which is a
//   digest of its rejoin token; the token itself never reaches the disk), its last session name (shown in the status,
//   the fallback below) and the unix time it was last written. Per world: records that are no player's (the Rivals
//   mode, the Civ owner table of the cities, which names its owners by stable key).
// * Records are versioned per feature ("space.colonies" v1, ...): a reader takes only versions it knows; a record of a
//   feature or version it does not know is kept as it is and written back (a newer mod's record survives an older
//   mod's save).
// * Written atomically (a temporary file, then a replace) after every save of the game the host makes (the save hook,
//   outside the frame); read when the host's world opens. A damaged or foreign file (another world line, a bad check
//   sum) is an empty store; the damaged file is kept beside as `.bad` for a look.
//
// The player key rule (BUG-1107 / BUG-1109 stay fixed): a player is found by its key only. The rejoin token (rejoin.h)
// is the same game's across restarts (BUG-1135: kept on the guest's disk per host address and name, net.rejoin_month:
// 30 days), so the same player comes back as itself. A player whose token changed (another PC, a reinstall, another
// host address, more than 30 days) is a new player: its things are NOT given by name automatically (another game
// under the same name must not get them, BUG-1109). The host is told instead and may hand them over by its word:
// `coop.store adopt <player>` moves the records of the stored player of the same name to that player (adopt()).
//
// Portable (no Windows, no game): tests/store_tests.cpp runs it natively.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace pstore {

constexpr int kFormat = 1;                     // the file's format line "sporecoop-store 1"
constexpr size_t kMaxPlayers = 64;             // players per world: the ones seen longest ago go first
constexpr size_t kMaxRecordBytes = 256 * 1024; // one record
constexpr size_t kMaxFileBytes = 8u << 20;     // the whole file (read: a bigger file is no store)

// Record names reserved for 0.7.17 (WP-0 of docs/plan-0.7.17.md; declared only: nothing reads or writes them yet).
// The data is each player's (kept under its stable key); the WP decides between player records and one world record
// that names its players by stable key (as civ.owners does), and documents the layout in docs/01-architecture.md.
constexpr const char* kRecCivWallet = "civ.wallet"; // WP-M1 (feat/w68-wallet): a player's own Civ money (civ.own_money)
constexpr const char* kRecHistory = "history";      // WP-H1 (feat/w70-history): consequence cards, trait progress, archetype
constexpr const char* kRecProgress = "progress";    // WP-P1/P2 (feat/w69-progress): Cell food / spent, Creature DNA / bar /
                                                    // brain level; WP-R1 (feat/w71-revive): the progress debt column

struct Record {
    uint16_t ver = 0;
    std::vector<uint8_t> data;
    bool operator==(const Record& o) const { return ver == o.ver && data == o.data; }
};

struct Player {
    std::string name; // the session name when last written
    int64_t seen = 0; // unix time
    std::map<std::string, Record> recs;
};

// FNV-1a 32 (the file's check sum)
inline uint32_t fnv32(std::string_view s)
{
    uint32_t h = 0x811C9DC5u;
    for (unsigned char c : s)
        h = (h ^ c) * 0x01000193u;
    return h;
}

// a 64-bit digest of `text` under `salt` (FNV-1a 64, then a finaliser): the stable key of a session player key
inline uint64_t digest(uint64_t salt, const std::string& text)
{
    uint64_t h = 0xCBF29CE484222325ull;
    auto add = [&h](uint8_t c) {
        h ^= c;
        h *= 0x100000001B3ull;
    };
    for (int i = 0; i < 8; i++)
        add((uint8_t)(salt >> (8 * i)));
    for (char c : text)
        add((uint8_t)c);
    h ^= h >> 33;
    h *= 0xFF51AFD7ED558CCDull;
    h ^= h >> 33;
    h *= 0xC4CEB9FE1A85EC53ull;
    h ^= h >> 33;
    return h;
}

// the stored key of a session player key (net::Session::player_key: "t:<hash of the token>" or "n:<name>"):
// "s:<16 hex>"; the host itself (its own things: a city it owns) is "host"; "" stays ""
inline std::string stable_key(uint64_t salt, const std::string& player_key, bool is_host = false)
{
    if (is_host)
        return "host";
    if (player_key.empty())
        return "";
    char b[24];
    snprintf(b, sizeof b, "s:%016llx", (unsigned long long)digest(salt, player_key));
    return b;
}

// BUG-1424 (NET-12 of the 0.7.15.5 audit): what a read of a store file found. Unreadable: the file may be there but
// could not be opened or read now (a sharing violation of another program, access denied, an I/O error)
enum class Got { Text, Missing, Unreadable };

// the salt file (salt.txt): what to do with what its read found. Every stored player's key is digest(salt, token):
// a new salt over the old file loses every stored player of every world of that host, so a new one only when the
// file is not there or holds no salt (that one is kept as salt.txt.bad); unreadable: no keys now, read again later.
// fix false: as 0.7.16 (any failure made a new salt and overwrote the file).
enum class SaltStep { Use, MakeNew, NoKeys };
inline SaltStep salt_step(Got got, bool parsed, bool fix)
{
    if (got == Got::Text && parsed)
        return SaltStep::Use;
    if (fix && got == Got::Unreadable)
        return SaltStep::NoKeys;
    return SaltStep::MakeNew;
}

// a world's file: unreadable is no empty store (its first write would replace every stored player of the world);
// the world stays closed and is read again. fix false: as 0.7.16 (an empty store, then written over the file)
enum class WorldStep { Parse, Empty, Wait };
inline WorldStep world_step(Got got, bool fix)
{
    if (got == Got::Text)
        return WorldStep::Parse;
    return fix && got == Got::Unreadable ? WorldStep::Wait : WorldStep::Empty;
}

// BUG-2215: Resolve a world's store path against an already-looked-up profile root.
// Returns empty when either the profile root is unavailable or `world` is not a valid "<slot>/<planet>" key.
inline std::string resolve_world_path(std::string_view root_dir, std::string_view world, char sep = '/')
{
    if (root_dir.empty())
        return "";
    size_t s = world.find('/');
    if (s == std::string_view::npos || s == 0 || s + 1 >= world.size() ||
        world.find('/', s + 1) != std::string_view::npos)
        return "";
    std::string out(root_dir);
    out.push_back(sep);
    out.append(world.substr(0, s));
    out.push_back(sep);
    out.append(world.substr(s + 1));
    out += ".txt";
    return out;
}

// BUG-2215: Distinguish an unavailable profile root / unresolved path from confirmed file absence on disk.
// Only a resolved non-empty path may probe the filesystem; an empty path yields Got::Unreadable so StoreHost
// keeps the store closed and retries instead of caching an empty bind.
template <class Path, class ReadPathFn>
inline Got read_resolved_world(const Path& path, std::string& text, ReadPathFn&& read_path_fn)
{
    text.clear();
    if (path.empty())
        return Got::Unreadable;
    return read_path_fn(path, text);
}

// Fast check for an already-normalized "<slot>/<planet>" world name (zero allocation fast path).
inline bool is_normalized_slot(std::string_view s)
{
    if (s.size() < 3 || s.front() == '/' || s.back() == '/')
        return false;
    size_t slashes = 0;
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c == '\\' || (c >= 'A' && c <= 'Z'))
            return false;
        if (c == '/')
            slashes++;
        if (c == '.' && i + 1 < s.size() && s[i + 1] == '.')
            return false;
    }
    return slashes == 1;
}

// the world name of a game key (world::current_game_key: "<save database dir>\<planet>.spo", lower case): its last
// two parts "<slot>/<planet>" ("game3/madas.spo"); "" when it has fewer
inline std::string world_of_game_key(std::string_view key)
{
    if (is_normalized_slot(key))
        return std::string(key);
    std::string k(key);
    for (auto& c : k)
        if (c == '\\')
            c = '/';
    while (!k.empty() && k.back() == '/')
        k.pop_back();
    size_t a = k.rfind('/');
    if (a == std::string::npos || a == 0)
        return "";
    size_t b = k.rfind('/', a - 1);
    std::string w = k.substr(b == std::string::npos ? 0 : b + 1);
    if (w.size() < 3 || w.front() == '/' || w.find('/') == std::string::npos || w.find("..") != std::string::npos)
        return "";
    for (auto& c : w)
        if (c >= 'A' && c <= 'Z')
            c = (char)(c - 'A' + 'a');
    return w;
}

// text in a line: printable ASCII but ' ' and '%' as is, everything else %XX (UTF-8 names round-trip)
inline std::string esc(const std::string& s)
{
    std::string o;
    for (unsigned char c : s) {
        if (c > 0x20 && c < 0x7F && c != '%')
            o += (char)c;
        else {
            char b[4];
            snprintf(b, sizeof b, "%%%02X", c);
            o += b;
        }
    }
    return o.empty() ? "%" : o; // "%" alone: the empty text
}
template <class T>
inline bool parse_number(std::string_view text, T& out, int base = 10)
{
    if (text.empty())
        return false;
    const char* end = text.data() + text.size();
    auto r = std::from_chars(text.data(), end, out, base);
    return r.ec == std::errc{} && r.ptr == end;
}

inline bool unesc(const std::string& s, std::string& out)
{
    out.clear();
    if (s == "%")
        return true;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] != '%') {
            out += s[i];
            continue;
        }
        if (i + 2 >= s.size())
            return false;
        unsigned v = 0;
        if (!parse_number(std::string_view(s).substr(i + 1, 2), v, 16))
            return false;
        out += (char)v;
        i += 2;
    }
    return true;
}
inline std::string hex(const std::vector<uint8_t>& d)
{
    static const char* x = "0123456789abcdef";
    std::string o;
    o.reserve(d.size() * 2);
    for (uint8_t c : d) {
        o += x[c >> 4];
        o += x[c & 15];
    }
    return o.empty() ? "-" : o;
}
inline bool unhex(const std::string& s, std::vector<uint8_t>& out)
{
    out.clear();
    if (s == "-")
        return true;
    if (s.size() % 2 || s.size() / 2 > kMaxRecordBytes)
        return false;
    auto v = [](char c) -> int {
        return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
    };
    for (size_t i = 0; i < s.size(); i += 2) {
        int a = v(s[i]), b = v(s[i + 1]);
        if (a < 0 || b < 0)
            return false;
        out.push_back((uint8_t)(a << 4 | b));
    }
    return true;
}

// a feature name: [a-z0-9._-], 1..40 characters
inline bool feature_ok(const std::string& f)
{
    if (f.empty() || f.size() > 40)
        return false;
    for (char c : f)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return false;
    return true;
}
inline bool key_ok(const std::string& k)
{
    if (k == "host")
        return true;
    if (k.size() != 18 || k[0] != 's' || k[1] != ':')
        return false;
    for (size_t i = 2; i < k.size(); i++)
        if (!((k[i] >= '0' && k[i] <= '9') || (k[i] >= 'a' && k[i] <= 'f')))
            return false;
    return true;
}

enum class Parsed : uint8_t { Ok, Empty, Foreign, Damaged };
inline const char* parsed_name(Parsed p)
{
    switch (p) {
    case Parsed::Ok: return "ok";
    case Parsed::Empty: return "empty";
    case Parsed::Foreign: return "another world's";
    case Parsed::Damaged: return "damaged";
    }
    return "?";
}

class Store {
public:
    std::string world;                     // "<slot>/<planet>"
    int64_t saved = 0;                     // unix time of the write
    std::map<std::string, Record> wrecs;   // world records
    std::map<std::string, Player> players; // stable key -> player

    void reset(const std::string& w)
    {
        world = w;
        saved = 0;
        wrecs.clear();
        players.clear();
        collect_depth_ = 0;
        protected_keys_.clear();
        pruned_keys_.clear();
        collection_error_.clear();
    }

    // the file's text for world `w`. Anything but this format (another version, another world, a cut or changed
    // file) is no store: the store is then empty for `w`
    Parsed parse(const std::string& text, const std::string& w)
    {
        reset(w);
        if (text.empty())
            return Parsed::Empty;
        if (text.size() > kMaxFileBytes)
            return Parsed::Damaged;
        // the check sum covers everything before the "end" line
        size_t endl = text.rfind("\nend ");
        if (endl == std::string::npos)
            return Parsed::Damaged;
        std::string_view body(text.data(), endl + 1);
        std::string_view checksum = std::string_view(text).substr(endl + 5);
        if (checksum.ends_with('\n'))
            checksum.remove_suffix(1);
        if (checksum.ends_with('\r'))
            checksum.remove_suffix(1);
        uint32_t sum = 0;
        if (checksum.size() != 8 || !parse_number(checksum, sum, 16) || sum != fnv32(body))
            return Parsed::Damaged;
        std::map<std::string, Record> wr;
        std::map<std::string, Player> pl;
        std::string fw;
        int64_t sv = 0;
        Player* cur = nullptr;
        size_t pos = 0;
        bool first = true;
        while (pos < body.size()) {
            size_t nl = body.find('\n', pos);
            std::string_view line = body.substr(pos, nl - pos);
            pos = nl + 1;
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (line.empty())
                continue;
            std::vector<std::string> t = split(line);
            if (t.empty())
                continue;
            if (first) {
                if (t.size() < 2 || t[0] != "sporecoop-store" || t[1] != std::to_string(kFormat))
                    return Parsed::Damaged;
                first = false;
                continue;
            }
            // Never skip a malformed player header and attach its records to the preceding player.
            if (t[0] == "world") {
                if (t.size() != 2 || !unesc(t[1], fw))
                    return Parsed::Damaged;
            } else if (t[0] == "saved") {
                if (t.size() != 2 || !parse_number(t[1], sv))
                    return Parsed::Damaged;
            } else if (t[0] == "w") {
                Record r;
                if (t.size() != 4 || !feature_ok(t[1]) || !rec(t[2], t[3], r))
                    return Parsed::Damaged;
                wr[t[1]] = std::move(r);
            } else if (t[0] == "p") {
                if (t.size() != 4 || !key_ok(t[1]) || pl.size() >= kMaxPlayers)
                    return Parsed::Damaged;
                Player& p = pl[t[1]];
                if (!parse_number(t[2], p.seen) || !unesc(t[3], p.name))
                    return Parsed::Damaged;
                cur = &p;
            } else if (t[0] == "r") {
                Record r;
                if (t.size() != 4 || !cur || !feature_ok(t[1]) || !rec(t[2], t[3], r))
                    return Parsed::Damaged;
                cur->recs[t[1]] = std::move(r);
            }
            // other lines: a newer format's, skipped
        }
        if (first)
            return Parsed::Damaged;
        if (fw != w)
            return Parsed::Foreign;
        saved = sv;
        wrecs = std::move(wr);
        players = std::move(pl);
        return Parsed::Ok;
    }

    std::string text() const
    {
        std::string o = "sporecoop-store " + std::to_string(kFormat) + "\n";
        o += "world " + esc(world) + "\n";
        o += "saved " + std::to_string((long long)saved) + "\n";
        for (auto& [f, r] : wrecs)
            o += "w " + f + " " + std::to_string(r.ver) + " " + hex(r.data) + "\n";
        for (auto& [k, p] : players) {
            if (p.recs.empty())
                continue; // a player with nothing kept is not written
            o += "p " + k + " " + std::to_string((long long)p.seen) + " " + esc(p.name) + "\n";
            for (auto& [f, r] : p.recs)
                o += "r " + f + " " + std::to_string(r.ver) + " " + hex(r.data) + "\n";
        }
        char b[24];
        snprintf(b, sizeof b, "end %08x\n", fnv32(o));
        return o + b;
    }

    // Encode and verify the snapshot fits within kMaxFileBytes so write_now never writes a file
    // that parse() would immediately reject as Damaged on the next load.
    bool encode_checked(std::string& out) const
    {
        out = text();
        return out.size() <= kMaxFileBytes;
    }

    // BUG-2170: RAII scope that defers player-cap pruning until all writes of a collection pass complete,
    // so intermediate insertions never evict and reinsert offline rows or discard unrelated feature records.
    struct CollectScope {
        Store& store;
        explicit CollectScope(Store& s) : store(s) { store.begin_collect(); }
        ~CollectScope() { store.finish_collect(); }
        CollectScope(const CollectScope&) = delete;
        CollectScope& operator=(const CollectScope&) = delete;
    };

    void begin_collect() { collect_depth_++; }
    void protect_player(const std::string& key)
    {
        if (key_ok(key))
            protected_keys_.insert(key);
    }
    void finish_collect()
    {
        if (collect_depth_ == 0)
            return;
        collect_depth_--;
        if (collect_depth_ == 0) {
            prune();
            protected_keys_.clear();
        }
    }
    bool was_pruned(const std::string& key) const { return pruned_keys_.count(key) != 0; }

    // BUG-2233: allow a feature save callback to signal an unrecoverable collection error (for example
    // a rejected oversized world record) so StoreHost aborts and rolls back the entire snapshot atomically.
    void fail_collection(std::string reason)
    {
        if (collection_error_.empty())
            collection_error_ = reason.empty() ? std::string("store collection failed") : std::move(reason);
    }
    void clear_collection_error() { collection_error_.clear(); }
    bool collection_failed() const { return !collection_error_.empty(); }
    const std::string& collection_error() const { return collection_error_; }

    // Record real session activity for an existing player without creating an empty player row.
    bool touch(const std::string& key, const std::string& name, int64_t now)
    {
        auto it = players.find(key);
        if (it == players.end())
            return false;
        if (!name.empty())
            it->second.name = name;
        if (now > it->second.seen)
            it->second.seen = now;
        return true;
    }

    // ---- per player ----
    // a player's record (any version: the caller checks r->ver); nullptr = none
    const Record* get(const std::string& key, const std::string& feature) const
    {
        auto p = players.find(key);
        if (p == players.end())
            return nullptr;
        auto r = p->second.recs.find(feature);
        return r == p->second.recs.end() ? nullptr : &r->second;
    }
    enum class PutStatus : uint8_t { Unchanged, Changed, Invalid, TooLarge };
    PutStatus put_checked(const std::string& key, const std::string& name, const std::string& feature, uint16_t ver,
                          std::vector<uint8_t> data, int64_t now, bool drop_empty = false, bool touch_seen = true)
    {
        if (!key_ok(key) || !feature_ok(feature))
            return PutStatus::Invalid;
        if (data.size() > kMaxRecordBytes)
            return PutStatus::TooLarge;
        if (drop_empty && data.empty())
            return erase(key, feature) ? PutStatus::Changed : PutStatus::Unchanged;
        Record r{ver, std::move(data)};
        auto pit = players.find(key);
        if (pit != players.end()) {
            Player& p = pit->second;
            if (!name.empty())
                p.name = name;
            auto it = p.recs.find(feature);
            if (it != p.recs.end() && it->second == r)
                return PutStatus::Unchanged;
            if (touch_seen)
                p.seen = std::max(p.seen, now);
            p.recs[feature] = std::move(r);
            if (collect_depth_ == 0)
                prune();
            return PutStatus::Changed;
        }
        pruned_keys_.erase(key);
        Player& p = players[key];
        if (!name.empty())
            p.name = name;
        if (touch_seen)
            p.seen = std::max(p.seen, now);
        p.recs[feature] = std::move(r);
        if (collect_depth_ == 0)
            prune();
        return PutStatus::Changed;
    }
    // true: changed. An empty `data` with `drop_empty` removes the record (a player with nothing left is not written)
    bool put(const std::string& key, const std::string& name, const std::string& feature, uint16_t ver,
             std::vector<uint8_t> data, int64_t now, bool drop_empty = false, bool touch_seen = true)
    {
        return put_checked(key, name, feature, ver, std::move(data), now, drop_empty, touch_seen) == PutStatus::Changed;
    }
    bool erase(const std::string& key, const std::string& feature)
    {
        auto p = players.find(key);
        if (p == players.end())
            return false;
        bool e = p->second.recs.erase(feature) != 0;
        if (p->second.recs.empty())
            players.erase(p);
        return e;
    }
    // every player with a record of `feature` (stable keys)
    std::vector<std::string> keys_with(const std::string& feature) const
    {
        std::vector<std::string> v;
        for (auto& [k, p] : players)
            if (p.recs.count(feature))
                v.push_back(k);
        return v;
    }
    std::string name_of(const std::string& key) const
    {
        auto p = players.find(key);
        return p == players.end() ? std::string() : p->second.name;
    }

    // ---- world records ----
    const Record* get_world(const std::string& feature) const
    {
        auto r = wrecs.find(feature);
        return r == wrecs.end() ? nullptr : &r->second;
    }
    PutStatus put_world_checked(const std::string& feature, uint16_t ver, std::vector<uint8_t> data)
    {
        if (!feature_ok(feature))
            return PutStatus::Invalid;
        if (data.size() > kMaxRecordBytes)
            return PutStatus::TooLarge;
        Record r{ver, std::move(data)};
        auto it = wrecs.find(feature);
        if (it != wrecs.end() && it->second == r)
            return PutStatus::Unchanged;
        wrecs[feature] = std::move(r);
        return PutStatus::Changed;
    }
    bool put_world(const std::string& feature, uint16_t ver, std::vector<uint8_t> data)
    {
        return put_world_checked(feature, ver, std::move(data)) == PutStatus::Changed;
    }
    bool erase_world(const std::string& feature) { return wrecs.erase(feature) != 0; }

    // NET-4 (BUG-1500): the players a world record names (tribe.owners, civ.owners keep the owner's key in the world
    // record only) get a one-byte marker record `marker` per player, so the file keeps their name (a player with no
    // record is not written) and by_name / the join hint find them after a reload. `owners`: key -> session name
    // ("" = the name the store has); a marker of a key not in `owners` goes. true: something changed
    bool mark_owners(const std::string& marker, const std::map<std::string, std::string>& owners, int64_t now)
    {
        bool changed = false;
        CollectScope scope(*this);
        for (auto& k : keys_with(marker))
            if (!owners.count(k))
                changed |= erase(k, marker);
        for (auto& [k, n] : owners) {
            if (k == "host" || !key_ok(k))
                continue;
            const bool active_owner = !n.empty();
            if (active_owner)
                protect_player(k);
            else if (was_pruned(k))
                continue; // Do not resurrect an offline player already pruned at capacity.
            const bool existed = players.count(k) != 0;
            const bool touch_new = !existed && active_owner;
            changed |= put(k, active_owner ? n : name_of(k), marker, 1, {1}, now, false, touch_new);
        }
        return changed;
    }

    // ---- the name fallback, on the host's word ----
    // the stored players of this session name (a session suffix " 2" .. " 9" of a second player of the name is not part
    // of it), except `but` (the player's own key)
    std::vector<std::string> by_name(const std::string& name, const std::string& but = "") const
    {
        std::string n = base_name(name);
        std::vector<std::string> v;
        for (auto& [k, p] : players)
            if (k != but && k != "host" && base_name(p.name) == n && !n.empty())
                v.push_back(k);
        return v;
    }
    // the records of `from` become `to`'s (where both have one, from's wins: it is the one the host hands over); the
    // world records that name `from` are the caller's (adopt_in() below for a key list). true: something moved
    bool adopt(const std::string& from, const std::string& to, const std::string& to_name, int64_t now)
    {
        if (from == to || !key_ok(to) || !players.count(from))
            return false;
        Player src = std::move(players[from]);
        players.erase(from);
        pruned_keys_.erase(to);
        Player& d = players[to];
        for (auto& [f, r] : src.recs)
            d.recs[f] = std::move(r);
        d.name = to_name.empty() ? src.name : to_name;
        d.seen = std::max({d.seen, src.seen, now});
        return true;
    }

    size_t records() const
    {
        size_t n = wrecs.size();
        for (auto& [k, p] : players)
            n += p.recs.size();
        return n;
    }

    // "Bob 2" -> "Bob" (net::Session makes a second "Bob" unique with " 2" .. " 9")
    static std::string base_name(const std::string& n)
    {
        if (n.size() > 2 && n[n.size() - 2] == ' ' && n.back() >= '2' && n.back() <= '9')
            return n.substr(0, n.size() - 2);
        return n;
    }

private:
    static std::vector<std::string> split(std::string_view line)
    {
        std::vector<std::string> t;
        size_t a = 0;
        // At most four valid fields. A fifth is enough to detect an invalid row.
        while (a < line.size() && t.size() < 5) {
            size_t b = line.find(' ', a);
            if (b == std::string::npos)
                b = line.size();
            if (b > a)
                t.emplace_back(line.substr(a, b - a));
            a = b + 1;
        }
        return t;
    }
    static bool rec(const std::string& ver, const std::string& data, Record& r)
    {
        return parse_number(ver, r.ver) && unhex(data, r.data);
    }
    uint32_t collect_depth_ = 0;
    std::set<std::string> protected_keys_;
    std::set<std::string> pruned_keys_;
    std::string collection_error_;

    void prune()
    {
        while (players.size() > kMaxPlayers) {
            auto pick = [&](bool respect_protected) {
                auto old = players.end();
                for (auto it = players.begin(); it != players.end(); ++it) {
                    if (it->first == "host")
                        continue;
                    if (respect_protected && protected_keys_.count(it->first))
                        continue;
                    if (old == players.end() || it->second.seen < old->second.seen)
                        old = it;
                }
                return old;
            };
            auto old = pick(true);
            if (old == players.end())
                old = pick(false);
            if (old == players.end())
                break;
            pruned_keys_.insert(old->first);
            players.erase(old);
        }
    }
};

// ---- small codecs for the records (little endian) ----
struct Out {
    std::vector<uint8_t> d;
    void u8(uint8_t v) { d.push_back(v); }
    void u16(uint16_t v) { u8((uint8_t)v), u8((uint8_t)(v >> 8)); }
    void u32(uint32_t v) { u16((uint16_t)v), u16((uint16_t)(v >> 16)); }
    void i32(int32_t v) { u32((uint32_t)v); }
    void f32(float v)
    {
        uint32_t u = 0;
        static_assert(sizeof u == sizeof v);
        memcpy(&u, &v, 4);
        u32(u);
    }
    void str(const std::string& s)
    {
        size_t n = std::min<size_t>(s.size(), 255);
        u8((uint8_t)n);
        d.insert(d.end(), s.begin(), s.begin() + n);
    }
};
struct In {
    const std::vector<uint8_t>& d;
    size_t p = 0;
    bool ok = true;
    explicit In(const std::vector<uint8_t>& v) : d(v) {}
    uint8_t u8()
    {
        if (p >= d.size()) {
            ok = false;
            return 0;
        }
        return d[p++];
    }
    uint16_t u16()
    {
        uint16_t a = u8();
        return (uint16_t)(a | u8() << 8);
    }
    uint32_t u32()
    {
        uint32_t a = u16();
        return a | (uint32_t)u16() << 16;
    }
    int32_t i32() { return (int32_t)u32(); }
    float f32()
    {
        uint32_t u = u32();
        float f = 0;
        memcpy(&f, &u, 4);
        return f;
    }
    std::string str()
    {
        size_t n = u8();
        if (!ok || p + n > d.size()) {
            ok = false;
            return "";
        }
        std::string s(d.begin() + p, d.begin() + p + n);
        p += n;
        return s;
    }
    bool end() const { return ok && p == d.size(); }
};

// Rate limiter for player-facing persistence failure notices (BUG-2123).
struct NoticeLimiter {
    double interval = 30.0;
    double last_at = -1e9;
    std::string last_tag;
    uint32_t shown = 0, suppressed = 0;

    bool allow(double now, std::string_view tag)
    {
        if (shown > 0 && last_tag == tag && now - last_at < interval) {
            suppressed++;
            return false;
        }
        last_at = now;
        last_tag.assign(tag.begin(), tag.end());
        shown++;
        return true;
    }
    void reset()
    {
        last_at = -1e9;
        last_tag.clear();
        shown = 0;
        suppressed = 0;
    }
};

// BUG-2127: Portable slot-binding and write-validation state machine for store.cpp (and tests/store_tests.cpp).
// Resolves the full normalized "<slot>/<planet>" key at every transition without a 1-second blind spot across
// same-planet-name slot switches, preserves the steady-state fast path, keeps imports/writes on hold when slot
// identity is unresolved or the file is unreadable, and tags queued writes with (world, open serial, epoch).
struct StoreHost {
    enum class TickAction : uint8_t {
        FastUnchanged,
        Held,
        Closed,
        UnresolvedClosed,
        WaitingUnreadable,
        Opened,
    };
    enum class WritePrep : uint8_t {
        NotOpen,
        SkipEmpty,
        TooLarge,
        CollectionFailed,
        Ready,
    };
    struct PendingWrite {
        bool active = false;
        std::string world;
        uint32_t serial = 0;
        uint32_t epoch = 0;
        std::string text;
    };

    Store cur;
    bool open = false;
    uint32_t serial = 0; // open generation (+1 on every open_world)
    std::string seen_name;
    bool seen_client = false;
    bool test_hold = false;
    Parsed parsed = Parsed::Empty;
    uint32_t reads = 0, writes = 0, write_fails = 0, bad_files = 0, saves = 0, opened_by_save = 0;
    uint32_t stale_writes_dropped = 0;
    double saved_at = -1.0; // BUG-2145: last observed verified save time of the open slot (-1: none)
    std::string saved_world;
    std::map<std::string, double> saved_at_by_world;
    struct CampaignSave { // BUG-2144: verified host campaign save event (non-client, non-scenario, full slot)
        uint32_t seq = 0;
        std::string world;
        double at = -1.0;
    };
    CampaignSave last_campaign_save;
    double unreadable_retry_at = -1.0;
    std::string unreadable_world;
    std::string last_error;
    PendingWrite pending;

    bool is_unreadable() const { return !open && !unreadable_world.empty(); }

    // BUG-2150: verify that a live resolved slot matches the currently open store before commands mutate it.
    bool matches_open(std::string_view resolved_slot) const
    {
        if (!open || !serial || cur.world.empty())
            return false;
        std::string w = world_of_game_key(resolved_slot);
        return !w.empty() && cur.world == w;
    }

    // BUG-2145: bind observed save timestamps to the full normalized "<slot>/<planet>" identity.
    void record_slot_save(const std::string& w, double now)
    {
        if (w.empty() || now < 0.0)
            return;
        if (!saved_at_by_world.count(w) && saved_at_by_world.size() >= 64) {
            auto oldest = saved_at_by_world.begin();
            for (auto it = saved_at_by_world.begin(); it != saved_at_by_world.end(); ++it)
                if (it->second < oldest->second)
                    oldest = it;
            saved_at_by_world.erase(oldest);
        }
        saved_at_by_world[w] = now;
        saved_world = w;
        last_campaign_save.seq++;
        last_campaign_save.world = w;
        last_campaign_save.at = now;
        if (open && cur.world == w)
            saved_at = now;
    }

    double saved_at_for(std::string_view slot) const
    {
        std::string w = world_of_game_key(slot);
        if (w.empty())
            return -1.0;
        auto it = saved_at_by_world.find(w);
        return it == saved_at_by_world.end() ? -1.0 : it->second;
    }

    double since_save(double now) const
    {
        if (!open || cur.world.empty())
            return -1.0;
        auto it = saved_at_by_world.find(cur.world);
        if (it == saved_at_by_world.end() || it->second < 0.0)
            return -1.0;
        return std::max(0.0, now - it->second);
    }

    void close_world(bool clear_unreadable = true)
    {
        open = false;
        cur.reset("");
        saved_at = -1.0;
        if (pending.active) {
            pending = {};
            stale_writes_dropped++;
        }
        if (clear_unreadable) {
            unreadable_world.clear();
            unreadable_retry_at = -1.0;
        }
    }

    void set_hold(bool hold)
    {
        if (hold)
            close_world(true);
        test_hold = hold;
    }

    // Open `w` from disk via `read_fn(w, text) -> Got`. On a real slot switch, cancels any pending deferred write
    // belonging to a different slot so old values can never land after switching slots.
    template <class ReadFn, class OnUnreadableFn, class OnRecoveredFn, class OnBadFn, class OnOpenedFn>
    bool open_world(const std::string& w, double now, bool unreadable_fix, ReadFn&& read_fn,
                    OnUnreadableFn&& on_unreadable, OnRecoveredFn&& on_recovered, OnBadFn&& on_bad,
                    OnOpenedFn&& on_opened)
    {
        if (w.empty())
            return false;
        if (pending.active && pending.world != w) {
            pending = {};
            stale_writes_dropped++;
        }
        std::string text;
        Got got = read_fn(w, text);
        WorldStep step = world_step(got, unreadable_fix);
        if (step == WorldStep::Wait) {
            bool first_warn = unreadable_world != w;
            unreadable_world = w;
            unreadable_retry_at = now + 1.0;
            open = false;
            cur.reset("");
            saved_at = -1.0;
            if (pending.active) {
                pending = {};
                stale_writes_dropped++;
            }
            if (first_warn)
                on_unreadable(w);
            return false;
        }
        if (unreadable_world == w)
            on_recovered(w);
        unreadable_world.clear();
        unreadable_retry_at = -1.0;
        bool has = step == WorldStep::Parse;
        parsed = cur.parse(has ? text : "", w);
        if (parsed == Parsed::Damaged || parsed == Parsed::Foreign) {
            bad_files++;
            on_bad(w, parsed);
        }
        if (has)
            reads++;
        open = true;
        serial++;
        auto saved_it = saved_at_by_world.find(w);
        saved_at = saved_it == saved_at_by_world.end() ? -1.0 : saved_it->second;
        on_opened(w, has, parsed);
        return true;
    }

    template <class ReadFn, class OnUnreadableFn, class OnRecoveredFn, class OnBadFn, class OnOpenedFn>
    TickAction tick(std::string_view resolved_slot, std::string_view world_name_now, bool client, bool in_scenario,
                    double now, bool unreadable_fix, ReadFn&& read_fn, OnUnreadableFn&& on_unreadable,
                    OnRecoveredFn&& on_recovered, OnBadFn&& on_bad, OnOpenedFn&& on_opened)
    {
        if (in_scenario)
            return TickAction::FastUnchanged;
        if (test_hold) {
            seen_name.assign(world_name_now.begin(), world_name_now.end());
            seen_client = client;
            return TickAction::Held;
        }
        if (client) {
            seen_name.assign(world_name_now.begin(), world_name_now.end());
            seen_client = true;
            if (open || !cur.world.empty() || pending.active || !unreadable_world.empty())
                close_world(true);
            return TickAction::Closed;
        }
        // Normal steady-state fast path: already open on the exact verified normalized slot (zero disk I/O / alloc).
        if (open && is_normalized_slot(resolved_slot) && resolved_slot == cur.world) {
            if (seen_client || seen_name != world_name_now) {
                seen_name.assign(world_name_now.begin(), world_name_now.end());
                seen_client = false;
            }
            return TickAction::FastUnchanged;
        }
        seen_name.assign(world_name_now.begin(), world_name_now.end());
        seen_client = false;

        std::string w = world_of_game_key(resolved_slot);
        if (w.empty()) {
            // Menu, SaveGame, unresolved snapshot.spo, or path not ready yet: hold imports and writes until
            // full slot identity is known (never keep an old slot open across an unresolved transition).
            if (open || !cur.world.empty() || pending.active || !unreadable_world.empty())
                close_world(true);
            return (world_name_now.empty() || world_name_now == "SaveGame") ? TickAction::Closed
                                                                            : TickAction::UnresolvedClosed;
        }
        if (open && cur.world == w)
            return TickAction::FastUnchanged;
        if (!open && unreadable_world == w && unreadable_retry_at >= 0.0 && now < unreadable_retry_at)
            return TickAction::WaitingUnreadable;
        bool ok = open_world(w, now, unreadable_fix, std::forward<ReadFn>(read_fn),
                             std::forward<OnUnreadableFn>(on_unreadable), std::forward<OnRecoveredFn>(on_recovered),
                             std::forward<OnBadFn>(on_bad), std::forward<OnOpenedFn>(on_opened));
        return ok ? TickAction::Opened : TickAction::WaitingUnreadable;
    }

    template <class ReadFn, class OnUnreadableFn, class OnRecoveredFn, class OnBadFn, class OnOpenedFn,
              class OnOpenedBySaveFn, class CollectFn, class WriteSyncFn>
    bool after_save(std::string_view resolved_slot, std::string_view world_name_now, bool client, bool in_scenario,
                    double now, bool unreadable_fix, ReadFn&& read_fn, OnUnreadableFn&& on_unreadable,
                    OnRecoveredFn&& on_recovered, OnBadFn&& on_bad, OnOpenedFn&& on_opened,
                    OnOpenedBySaveFn&& on_opened_by_save, CollectFn&& collect_fn, WriteSyncFn&& write_sync_fn)
    {
        saves++;
        if (client || in_scenario)
            return false;
        std::string w = world_of_game_key(resolved_slot);
        if (w.empty())
            return false;
        test_hold = false;
        if (!open || cur.world != w) {
            seen_name.assign(world_name_now.begin(), world_name_now.end());
            seen_client = false;
            if (!open_world(w, now, unreadable_fix, std::forward<ReadFn>(read_fn),
                            std::forward<OnUnreadableFn>(on_unreadable), std::forward<OnRecoveredFn>(on_recovered),
                            std::forward<OnBadFn>(on_bad), std::forward<OnOpenedFn>(on_opened)))
                return false; // unreadable: hold save, never collect or overwrite
            opened_by_save++;
            on_opened_by_save();
        }
        record_slot_save(w, now);
        Store prev_snapshot = cur;
        cur.clear_collection_error();
        collect_fn();
        if (cur.collection_failed()) {
            write_fails++;
            last_error = cur.collection_error();
            cur = std::move(prev_snapshot);
            return false;
        }
        if (!write_sync_fn()) {
            // Preserve the last snapshot on either an oversized encode (BUG-2123) or a disk failure.
            cur = std::move(prev_snapshot);
            return false;
        }
        return true;
    }

    WritePrep prepare_write(bool force, bool file_exists, int64_t unix_now, std::string& encoded)
    {
        encoded.clear();
        if (!open || cur.world.empty() || !serial)
            return WritePrep::NotOpen;
        if (cur.collection_failed()) {
            write_fails++;
            last_error = cur.collection_error();
            return WritePrep::CollectionFailed;
        }
        if (!force && !cur.records() && !file_exists)
            return WritePrep::SkipEmpty;
        cur.saved = unix_now;
        if (!cur.encode_checked(encoded)) {
            write_fails++;
            last_error = "store exceeds max file size (" + std::to_string(encoded.size()) + " > " +
                         std::to_string(kMaxFileBytes) + " bytes)";
            return WritePrep::TooLarge;
        }
        return WritePrep::Ready;
    }

    // Queue an async write tagged with (world, serial, epoch). Returns true if no job was pending yet.
    bool queue_pending(std::string encoded, uint32_t epoch = 0)
    {
        bool already = pending.active;
        pending = PendingWrite{true, cur.world, serial, epoch, std::move(encoded)};
        return !already;
    }

    // Cancel a queued async write targeting `w` when superseded by a synchronous write for the same world.
    void supersede_pending(std::string_view w)
    {
        if (pending.active && pending.world == w)
            pending = {};
    }

    template <class WriteFn>
    bool write_sync(const std::string& encoded, WriteFn&& commit)
    {
        supersede_pending(cur.world);
        return commit(cur.world, encoded);
    }

    // Take a queued async write ONLY if it still matches the current open (world, serial, epoch).
    bool take_pending_checked(PendingWrite& out, uint32_t cur_epoch = 0)
    {
        if (!pending.active)
            return false;
        PendingWrite j = std::move(pending);
        pending = {};
        if (!open || cur.world != j.world || serial != j.serial ||
            (j.epoch != 0 && cur_epoch != 0 && j.epoch != cur_epoch)) {
            stale_writes_dropped++;
            return false;
        }
        out = std::move(j);
        return true;
    }

    // Flush a valid pending write at process shutdown (any real slot switch already cleared `pending`).
    bool take_pending_for_unload(PendingWrite& out)
    {
        if (!pending.active || pending.world.empty())
            return false;
        out = std::move(pending);
        pending = {};
        return true;
    }
};

} // namespace pstore
