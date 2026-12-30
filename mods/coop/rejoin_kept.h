// The rejoin tokens of clean leaves, kept on disk across a restart of the game (BUG-1135), see rejoin.h.
//
// A clean leave keeps its token for the same host address and the same name (BUG-1001). In memory only, a restart of
// the game sent a fresh token, and the host (which keys the kept Space state by the token, BUG-1107) gave none of the
// player's colonies, hold, badges or budget back. The file keeps those tokens next to the slot files, one line per
// (host, name) pair, under a salted 64-bit hash of the pair: the file holds no readable host address or name. An entry
// is used only for a join to the same host address under the same name (never sent to another host or under another
// name: "no stable id follows a player from host to host" stays true), expires after `ttl` (a day; 30 days with
// net.rejoin_month, BUG-1150: the per-player store on the host's disk, player_store.h, finds a player by this token, and
// the next evening of a weekly game is more than a day later) and the file keeps at most kMax entries (the oldest go
// first).
//
// Portable (no Windows): tests/space_tests.cpp runs it natively.
#pragma once

#include <algorithm>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace rejoin {

// Outcome of reading the on-disk kept-tokens file before updating it: a transient sharing or I/O
// failure (Unreadable) must never cause disk_put() to overwrite previously saved hosts with one entry.
enum class DiskRead : uint8_t { Ok, Missing, Unreadable, Corrupt };

// Outcome of reading the crash-recovery slot file (BUG-2135): distinguish temporary I/O unavailability
// from an empty, damaged, or unrelated-pair slot so lookup_join never mints and overwrites a recoverable
// first-session token on a transient slot read error.
enum class SlotRead : uint8_t { Ok, Empty, Unrelated, Unreadable };

struct SlotResult {
    SlotRead status = SlotRead::Empty;
    uint64_t token = 0;
};

inline bool disk_put_may_write(DiskRead st) { return st != DiskRead::Unreadable; }

class KeptFile {
public:
    static constexpr int64_t kTtl = 24 * 3600;           // s: an entry older than a day is gone (net.rejoin_month off)
    static constexpr int64_t kTtlMonth = 30 * 24 * 3600; // s: ... older than 30 days (BUG-1150, net.rejoin_month)
    static constexpr size_t kMax = 16;                   // entries
    int64_t ttl = kTtl; // the caller's choice of the two

    struct Entry {
        uint64_t key = 0, token = 0;
        int64_t at = 0; // unix time of the leave that kept it
    };

    // the file's text; anything that is not this format (another version, a damaged file) is an empty store
    bool parse(const std::string& text)
    {
        salt_ = 0;
        e_.clear();
        size_t pos = 0;
        bool first = true;
        while (pos < text.size()) {
            size_t nl = text.find('\n', pos);
            std::string line = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
            pos = nl == std::string::npos ? text.size() : nl + 1;
            if (line.empty())
                continue;
            unsigned long long a = 0, b = 0;
            long long t = 0;
            if (first) {
                if (sscanf(line.c_str(), "sporecoop-rejoin 1 %16llx", &a) != 1 || !a) {
                    e_.clear();
                    return false;
                }
                salt_ = a;
                first = false;
                continue;
            }
            if (sscanf(line.c_str(), "%16llx %16llx %lld", &a, &b, &t) == 3 && a && b && e_.size() < kMax)
                e_.push_back({a, b, t});
        }
        return salt_ != 0;
    }

    std::string text() const
    {
        if (!salt_)
            return "";
        char b[80];
        snprintf(b, sizeof b, "sporecoop-rejoin 1 %016llx\n", (unsigned long long)salt_);
        std::string o = b;
        for (auto& x : e_) {
            snprintf(b, sizeof b, "%016llx %016llx %lld\n", (unsigned long long)x.key, (unsigned long long)x.token,
                     (long long)x.at);
            o += b;
        }
        return o;
    }

    // a new file takes a random salt (the caller's random source; 0 is not a salt)
    void ensure_salt(uint64_t random)
    {
        if (!salt_)
            salt_ = random ? random : 0x5EC0C0DE5EC0C0DEull;
    }
    uint64_t salt() const { return salt_; }

    // the key of a (host address, name) pair in this file: FNV-1a over the salt, the address, a 0 byte, the name, then
    // a 64-bit finaliser. 0 without a salt
    uint64_t key(const std::string& host, const std::string& name) const
    {
        if (!salt_)
            return 0;
        uint64_t h = 0xCBF29CE484222325ull;
        auto add = [&h](uint8_t c) {
            h ^= c;
            h *= 0x100000001B3ull;
        };
        for (int i = 0; i < 8; i++)
            add((uint8_t)(salt_ >> (8 * i)));
        for (char c : host)
            add((uint8_t)c);
        add(0);
        for (char c : name)
            add((uint8_t)c);
        h ^= h >> 33;
        h *= 0xFF51AFD7ED558CCDull;
        h ^= h >> 33;
        h *= 0xC4CEB9FE1A85EC53ull;
        h ^= h >> 33;
        return h ? h : 1;
    }

    // Check ordering first, then subtract as unsigned so even a damaged INT64_MIN timestamp is safe.
    bool current(const Entry& x, int64_t now) const
    {
        return x.at <= now && ttl >= 0 && (uint64_t)now - (uint64_t)x.at <= (uint64_t)ttl;
    }

    // drop the entries older than ttl (and any from the future: a clock set back). true: something went
    bool expire(int64_t now)
    {
        size_t n = e_.size();
        e_.erase(std::remove_if(e_.begin(), e_.end(), [this, now](const Entry& x) { return !current(x, now); }),
                 e_.end());
        return e_.size() != n;
    }

    // the token kept for this pair, 0 = none (expired entries do not count)
    uint64_t find(const std::string& host, const std::string& name, int64_t now) const
    {
        uint64_t k = key(host, name);
        for (auto& x : e_)
            if (k && x.key == k && current(x, now))
                return x.token;
        return 0;
    }

    // keep the token of a clean leave for this pair (replaces the pair's old one; the oldest entry goes when full)
    void put(const std::string& host, const std::string& name, uint64_t token, int64_t now)
    {
        uint64_t k = key(host, name);
        if (!k || !token)
            return;
        e_.erase(std::remove_if(e_.begin(), e_.end(), [k](const Entry& x) { return x.key == k; }), e_.end());
        expire(now);
        while (e_.size() >= kMax)
            e_.erase(std::min_element(e_.begin(), e_.end(), [](const Entry& a, const Entry& b) { return a.at < b.at; }));
        e_.push_back({k, token, now});
    }

    // forget the pair (a join that was refused as another game's would not take it again)
    void erase(const std::string& host, const std::string& name)
    {
        uint64_t k = key(host, name);
        e_.erase(std::remove_if(e_.begin(), e_.end(), [k](const Entry& x) { return x.key == k; }), e_.end());
    }

    size_t size() const { return e_.size(); }

private:
    uint64_t salt_ = 0;
    std::vector<Entry> e_;
};

// NET-2 (BUG-1498): the slot file (rejoin-<instance>-<slot>.txt) holds the token of the current join and, since 0.7.17,
// for whom: a hash of the host address and the name (`<token> <pair>`, both 16 hex digits). The slot outlives a crash
// and a join that failed at once (an address that does not parse): the next join sent that token although it went to
// another host (or under another name), the kept token of a clean leave lost against it and the host's per-player
// store did not know the player. A slot of another pair is ignored now (net.rejoin_slot_pair); a slot written by an
// older version (the token alone) still counts for any join, as before.
struct SlotLine {
    uint64_t token = 0, pair = 0; // pair 0: an older version's slot (no pair)

    // the pair's hash: KeptFile::key under a fixed salt (the slot is emptied by every clean end; no plain address)
    static uint64_t pair_of(const std::string& host, const std::string& name)
    {
        KeptFile k;
        k.ensure_salt(0x51071A1BC0DE5107ull);
        return k.key(host, name);
    }
    static std::string text(uint64_t token, uint64_t pair)
    {
        if (!token)
            return "";
        char b[48];
        snprintf(b, sizeof b, "%016llx %016llx\n", (unsigned long long)token, (unsigned long long)pair);
        return b;
    }
    template <class Truncate, class Write, class Flush>
    static bool replace(const std::string& bytes, Truncate truncate, Write write, Flush flush)
    {
        // The handle is locked for the session. Remove the old pair and line
        // terminator first so no prefix of a failed write can parse as a slot.
        return truncate() && (bytes.empty() || write(bytes)) && flush();
    }

    // the slot's bytes; false: no token (empty, damaged)
    bool parse(const std::string& t)
    {
        token = pair = 0;
        // Both writers terminate the line. Without that delimiter a short write of the paired
        // format can look exactly like a legacy token and would be sent to an unrelated host.
        size_t end = t.size();
        if (!end || t[--end] != '\n')
            return false;
        if (end && t[end - 1] == '\r')
            --end;
        if (end != 16 && (end != 33 || t[16] != ' '))
            return false;
        auto field = [](const char* p, uint64_t& out) {
            auto r = std::from_chars(p, p + 16, out, 16);
            return r.ec == std::errc{} && r.ptr == p + 16 && out != 0;
        };
        uint64_t a = 0, b = 0;
        if (!field(t.data(), a) || (end == 33 && !field(t.data() + 17, b)))
            return false;
        token = a;
        pair = b;
        return true;
    }
    // may a join of this pair send the slot's token? (pair_check off: always, 0.7.16.1)
    bool usable_for(uint64_t want, bool pair_check) const { return token && (!pair_check || !pair || pair == want); }
};

enum class TokenSource : uint8_t {
    None,
    TestOther,
    Slot,
    Memory,
    Disk,
    FreshMissing,
    FreshNoEntry,
    FreshCorrupt,
    FreshDiskOff,
};

struct JoinLookup {
    uint64_t token = 0;
    DiskRead disk = DiskRead::Ok;
    TokenSource source = TokenSource::None;
    SlotRead slot = SlotRead::Empty;
    bool ok() const { return token != 0 && source != TokenSource::None; }
    bool unreadable() const
    {
        return source == TokenSource::None && (disk == DiskRead::Unreadable || slot == SlotRead::Unreadable);
    }
};

inline uint64_t find_forms(const KeptFile& f, const std::string& canon, const std::string& trimmed,
                           const std::string& raw, const std::string& name, int64_t now)
{
    uint64_t t = f.find(canon, name, now);
    if (!t && trimmed != canon)
        t = f.find(trimmed, name, now);
    if (!t && raw != trimmed && raw != canon)
        t = f.find(raw, name, now);
    return t;
}

struct KeptEntry {
    std::string host, name;
    uint64_t token = 0;
};

// Portable rejoin token lookup and session bookkeeping (BUG-1001, BUG-1135, BUG-1498, BUG-2122).
// Reads at most one consistent kept-file image per lookup attempt, searches canonical -> trimmed -> raw
// in order, respects valid crash-recovery slot or in-memory session identities, and never mints or saves
// a replacement identity on DiskRead::Unreadable.
struct SessionState {
    uint64_t cur = 0;
    std::string cur_host, cur_name;
    bool cur_other = false;
    bool slot_owned = false; // true iff this active session owns the current recovery slot entry (BUG-2135)
    uint64_t mem = 0;
    std::string mem_host, mem_name;
    std::vector<KeptEntry> kept;

    uint64_t kept_for(const std::string& host, const std::string& name) const
    {
        for (const auto& k : kept)
            if (k.host == host && k.name == name)
                return k.token;
        return 0;
    }

    uint64_t kept_for_forms(const std::string& canon, const std::string& trimmed, const std::string& raw,
                            const std::string& name) const
    {
        uint64_t t = kept_for(canon, name);
        if (!t && trimmed != canon)
            t = kept_for(trimmed, name);
        if (!t && raw != trimmed && raw != canon)
            t = kept_for(raw, name);
        return t;
    }

    template <class Io>
    JoinLookup lookup_join(Io& io, const std::string& raw, const std::string& trimmed, const std::string& canon,
                           const std::string& name, bool test_other, bool disk_fix)
    {
        cur_other = test_other;
        slot_owned = false;
        if (test_other) {
            cur = io.fresh();
            cur_host = canon;
            cur_name = name;
            return {cur, DiskRead::Ok, TokenSource::TestOther, SlotRead::Empty};
        }
        io.open_slot();
        const uint64_t pair = SlotLine::pair_of(canon, name);
        const uint64_t legacy_pair = (trimmed != canon) ? SlotLine::pair_of(trimmed, name) : 0;

        // 1. Respect an existing crash-recovery / in-slot identity for this (host, name) pair,
        //    and distinguish temporary slot I/O unavailability from absent or unrelated entries (BUG-2135).
        SlotResult sr = io.read_slot(pair, legacy_pair);
        if (sr.status == SlotRead::Unreadable) {
            cur = 0;
            cur_host.clear();
            cur_name.clear();
            cur_other = false;
            slot_owned = false;
            return {0, DiskRead::Ok, TokenSource::None, SlotRead::Unreadable};
        }
        if (sr.status == SlotRead::Ok && sr.token) {
            cur = sr.token;
            cur_host = canon;
            cur_name = name;
            slot_owned = io.has_slot();
            return {cur, DiskRead::Ok, TokenSource::Slot, SlotRead::Ok};
        }

        // 2. Respect an existing in-memory clean-leave identity from this process.
        uint64_t found = kept_for_forms(canon, trimmed, raw, name);
        TokenSource src = TokenSource::Memory;
        DiskRead disk_st = DiskRead::Ok;

        // 3. Read one consistent on-disk kept-file image and search canonical -> trimmed -> raw.
        if (!found) {
            if (!disk_fix) {
                src = TokenSource::FreshDiskOff;
            } else {
                KeptFile f;
                disk_st = io.disk_load(f);
                if (disk_st == DiskRead::Unreadable) {
                    cur = 0;
                    cur_host.clear();
                    cur_name.clear();
                    cur_other = false;
                    slot_owned = false;
                    return {0, DiskRead::Unreadable, TokenSource::None, sr.status};
                }
                if (disk_st == DiskRead::Ok) {
                    found = find_forms(f, canon, trimmed, raw, name, io.now_unix());
                    src = found ? TokenSource::Disk : TokenSource::FreshNoEntry;
                } else if (disk_st == DiskRead::Missing) {
                    src = TokenSource::FreshMissing;
                } else {
                    src = TokenSource::FreshCorrupt;
                }
            }
        }

        // 4. Commit chosen or freshly minted token into the slot (or in-process fallback).
        uint64_t t = found;
        if (!io.has_slot()) {
            if (mem_host != canon || mem_name != name)
                mem = 0;
            if (t)
                mem = t;
            if (!mem)
                mem = io.fresh();
            mem_host = canon;
            mem_name = name;
            t = mem;
            slot_owned = false;
        } else {
            if (!t)
                t = io.fresh();
            if (!io.write_slot(t, pair)) {
                if (mem_host != canon || mem_name != name)
                    mem = 0;
                if (!mem)
                    mem = t;
                mem_host = canon;
                mem_name = name;
                t = mem;
                slot_owned = false;
            } else {
                slot_owned = true;
            }
        }
        cur = t;
        cur_host = canon;
        cur_name = name;
        return {cur, disk_st, src, sr.status};
    }

    // Clear the active session. When `keep` and `persist_disk` are enabled, only erase the recovery slot after
    // durable persistence to the kept-tokens file is confirmed (BUG-2135); explicit forget (`keep == false`)
    // always clears an owned slot, and a failed lookup (`slot_owned == false`) never erases an unrecovered slot.
    template <class Io>
    bool clear(Io& io, bool keep, bool persist_disk = true)
    {
        bool persisted = true;
        const bool owned = slot_owned;
        if (keep && cur && !cur_other) {
            auto it = kept.begin();
            while (it != kept.end() && !(it->host == cur_host && it->name == cur_name))
                ++it;
            if (it != kept.end())
                it->token = cur;
            else {
                if (kept.size() >= 8)
                    kept.erase(kept.begin());
                kept.push_back({cur_host, cur_name, cur});
            }
            if (persist_disk)
                persisted = io.disk_put(cur_host, cur_name, cur);
        }
        const uint64_t prev_cur = cur;
        const std::string prev_host = cur_host;
        const std::string prev_name = cur_name;
        const bool prev_other = cur_other;
        cur = 0;
        cur_host.clear();
        cur_name.clear();
        cur_other = false;
        slot_owned = false;
        mem = 0;
        mem_host.clear();
        mem_name.clear();
        if (io.has_slot()) {
            if (owned && persisted) {
                io.write_slot(0, 0);
            } else if (keep && prev_cur && !prev_other && !persisted && !owned) {
                io.write_slot(prev_cur, SlotLine::pair_of(prev_host, prev_name));
            }
        }
        return persisted;
    }

    void reset_process()
    {
        kept.clear();
        cur = 0;
        cur_host.clear();
        cur_name.clear();
        cur_other = false;
        slot_owned = false;
        mem = 0;
        mem_host.clear();
        mem_name.clear();
    }
};

struct PendingJoin {
    static constexpr int kMaxRetries = 5;
    static constexpr double kRetryDelay = 0.15;

    enum class Step : uint8_t { Idle, Wait, RetryNow, Cancelled, Exhausted };

    bool active = false;
    std::string addr;
    std::string canon;
    std::string name;
    std::string profile;
    int retries_done = 0;
    double next_at = 0.0;

    void cancel()
    {
        active = false;
        addr.clear();
        canon.clear();
        name.clear();
        profile.clear();
        retries_done = 0;
        next_at = 0.0;
    }

    void start(const std::string& raw_addr, const std::string& canon_addr, const std::string& player_name,
               const std::string& profile_tag, double now)
    {
        active = true;
        addr = raw_addr;
        canon = canon_addr;
        name = player_name;
        profile = profile_tag;
        retries_done = 0;
        next_at = now + kRetryDelay;
    }

    bool matches(const std::string& canon_addr, const std::string& player_name, const std::string& profile_tag) const
    {
        return active && canon == canon_addr && name == player_name && profile == profile_tag;
    }

    Step poll(double now, bool session_open, const std::string& cur_name, const std::string& cur_profile)
    {
        if (!active)
            return Step::Idle;
        if (session_open || cur_name != name || cur_profile != profile) {
            cancel();
            return Step::Cancelled;
        }
        if (now < next_at)
            return Step::Wait;
        return Step::RetryNow;
    }

    Step on_still_unreadable(double now)
    {
        if (!active)
            return Step::Idle;
        retries_done++;
        if (retries_done >= kMaxRetries) {
            cancel();
            return Step::Exhausted;
        }
        next_at = now + kRetryDelay;
        return Step::Wait;
    }
};

// Implemented in rejoin.cpp (Windows runtime); declared here so session_glue.cpp can consume lookup results.
JoinLookup lookup_token_for_join(int instance, const std::string& host, const std::string& name);
std::string canonical_host(const std::string& raw);
std::string profile_tag(int instance);

} // namespace rejoin
