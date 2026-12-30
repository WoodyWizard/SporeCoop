// The rejoin token file (BUG-0235), see rejoin.h.
#include "rejoin.h"
#include "fixes.h"
#include "net/protocol.h"
#include "net/udp.h"
#include "rejoin_kept.h"

#include <windows.h>
#include <shlobj.h>

#include <cctype>
#include <cstdio>
#include <ctime>
#include <string>
#include <vector>

namespace rejoin {

static HANDLE g_slot = INVALID_HANDLE_VALUE;
static bool g_tried = false;
static bool g_path_unavailable = false;
static SessionState g_state;

// BUG-1135: the token of a clean leave is also kept on disk (rejoin-<instance>-<slot>-kept.txt, rejoin_kept.h: a salted
// hash of host address and name, 30 days with net.rejoin_month (BUG-1150), at most 16), so the same game after a restart is the same player to that host
// and gets its kept Space state back (BUG-1107 keys it by the token). The file belongs to the slot this game holds
// exclusively: another game of this PC (another slot, another instance) never reads it. `coop.fix net.rejoin_disk off`:
// memory only (a restart sends a fresh token).
static bool g_disk_fix = true;
COOP_FIX("net.rejoin_disk", "BUG-1135", g_disk_fix,
         "net: the token of a clean leave is kept on disk for that host and name (hashed), so after a restart of "
         "the game the host gives the player's kept things back");
static std::wstring g_kept_path; // of the slot taken (empty: no slot, no disk)
// BUG-1150: a day was too short for the per-player store on the host's disk (player_store.h finds a player by its
// token): a weekly game's next evening came with a fresh token and the guest was a new player. 30 days now.
// `coop.fix net.rejoin_month off`: a day (0.7.15 before E1).
static bool g_month_fix = true;
COOP_FIX("net.rejoin_month", "BUG-1150", g_month_fix,
         "net: the token of a clean leave is kept on disk for 30 days (not a day), so the host's store of the player's "
         "things finds the player the next week too");

// NET-2 (BUG-1498, rejoin_kept.h SlotLine): the slot names the host and name its token was written for; a join to
// another host or under another name does not send it (a join that failed at once, a crash then another host), so the
// token a clean leave kept for this host wins again. `coop.fix net.rejoin_slot_pair off`: any join takes the slot's
// token (0.7.16.1). tests: `coop.rejoin slot` prints whether the slot holds a token for the current pair
static bool g_slot_pair_fix = true;
COOP_FIX("net.rejoin_slot_pair", "BUG-1498", g_slot_pair_fix,
         "net: the rejoin token a crash or a failed join left behind is sent only to the host and under the name it was "
         "made for, so the token kept for this host comes back after a failed join");

static uint64_t fresh()
{
    LARGE_INTEGER q;
    QueryPerformanceCounter(&q);
    static uint64_t n = 0;
    uint64_t x = (uint64_t)q.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32) ^ GetTickCount64() ^
                 (++n * 0x9E3779B97F4A7C15ull) ^ (uint64_t)(uintptr_t)&n;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return x ? x : 1;
}

static void open_slot(int inst)
{
    if (g_slot != INVALID_HANDLE_VALUE)
        return;
    if (g_tried && !g_path_unavailable)
        return;
    g_tried = true;
    g_path_unavailable = false;
    wchar_t p[MAX_PATH] = {};
    if (FAILED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p)) || !p[0]) { // profile-aware (hooked)
        g_path_unavailable = true;
        return;
    }
    std::wstring dir = std::wstring(p) + L"\\SporeCoop";
    CreateDirectoryW(dir.c_str(), nullptr);
    for (int slot = 1; slot <= 8; slot++) {
        std::wstring f = dir + L"\\rejoin-" + std::to_wstring(inst) + L"-" + std::to_wstring(slot) + L".txt";
        HANDLE h = CreateFileW(f.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS,
                               FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            g_slot = h;
            g_kept_path = dir + L"\\rejoin-" + std::to_wstring(inst) + L"-" + std::to_wstring(slot) + L"-kept.txt";
            return;
        }
    }
}

// Read the crash-recovery slot once and distinguish I/O unavailability from empty or unrelated pairs (BUG-1498, BUG-2135).
static SlotResult read_slot(uint64_t pair, uint64_t legacy_pair = 0)
{
    if (g_slot == INVALID_HANDLE_VALUE)
        return {g_path_unavailable ? SlotRead::Unreadable : SlotRead::Empty, 0};
    char b[64] = {};
    DWORD n = 0;
    if (SetFilePointer(g_slot, 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER ||
        !ReadFile(g_slot, b, sizeof b - 1, &n, nullptr))
        return {SlotRead::Unreadable, 0};
    if (n == 0)
        return {SlotRead::Empty, 0};
    SlotLine l;
    if (!l.parse(std::string(b, n)))
        return {SlotRead::Empty, 0};
    if (l.usable_for(pair, g_slot_pair_fix) ||
        (legacy_pair && legacy_pair != pair && l.usable_for(legacy_pair, g_slot_pair_fix)))
        return {SlotRead::Ok, l.token};
    return {SlotRead::Unrelated, 0};
}

static bool write_slot(uint64_t v, uint64_t pair = 0)
{
    std::string b = SlotLine::text(v, pair); // "" (v 0): the slot is emptied
    DWORD n = 0;
    if (SetFilePointer(g_slot, 0, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER)
        return false;
    return SlotLine::replace(b, [] { return SetEndOfFile(g_slot) != 0; },
                             [&](const std::string& bytes) {
                                 return WriteFile(g_slot, bytes.data(), (DWORD)bytes.size(), &n, nullptr) && n == bytes.size();
                             },
                             [] { return FlushFileBuffers(g_slot) != 0; });
}

static DiskRead disk_load(KeptFile& f)
{
    f = KeptFile();
    f.ttl = g_month_fix ? KeptFile::kTtlMonth : KeptFile::kTtl;
    if (g_kept_path.empty())
        return g_path_unavailable ? DiskRead::Unreadable : DiskRead::Missing;
    HANDLE h = CreateFileW(g_kept_path.c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND)
            return DiskRead::Missing;
        return DiskRead::Unreadable;
    }
    char b[4096];
    DWORD n = 0;
    bool ok = ReadFile(h, b, sizeof b - 1, &n, nullptr) != 0;
    CloseHandle(h);
    if (!ok)
        return DiskRead::Unreadable;
    return f.parse(std::string(b, n)) ? DiskRead::Ok : DiskRead::Corrupt;
}

static bool disk_save(const KeptFile& f)
{
    if (g_kept_path.empty())
        return false;
    std::string t = f.text();
    if (t.empty())
        return false;
    std::wstring tmp = g_kept_path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return false;
    DWORD n = 0;
    bool ok = WriteFile(h, t.data(), (DWORD)t.size(), &n, nullptr) && n == (DWORD)t.size();
    ok = ok && FlushFileBuffers(h);
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), g_kept_path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

static int64_t now_unix() { return (int64_t)time(nullptr); }

static bool disk_put(const std::string& host, const std::string& name, uint64_t token)
{
    if (!g_disk_fix)
        return true;
    if (g_kept_path.empty())
        return false;
    KeptFile f;
    DiskRead st = disk_load(f);
    if (!disk_put_may_write(st))
        return false; // transient read/sharing failure: keep existing saved hosts intact and retain recovery slot
    if (st == DiskRead::Corrupt)
        MoveFileExW(g_kept_path.c_str(), (g_kept_path + L".bad").c_str(), MOVEFILE_REPLACE_EXISTING);
    f.ensure_salt(fresh());
    f.put(host, name, token, now_unix());
    return disk_save(f);
}

static std::string trim_addr(const std::string& raw)
{
    size_t a = 0, b = raw.size();
    while (a < b && isspace((unsigned char)raw[a]))
        a++;
    while (b > a && isspace((unsigned char)raw[b - 1]))
        b--;
    return raw.substr(a, b - a);
}

// Canonicalize join address to lowercase host:port (appending default port when omitted)
// so "192.168.1.5", "192.168.1.5:47810", and " MyHost.local " map to one rejoin identity.
static std::string canonical_addr(const std::string& raw)
{
    net::Endpoint ep;
    std::string err, name;
    if (net::Endpoint::parse_numeric(raw, net::kDefaultPort, ep, err, &name))
        return ep.str();
    if (!name.empty() && ep.port != 0) {
        for (auto& c : name)
            c = (char)tolower((unsigned char)c);
        return name + ":" + std::to_string(ep.port);
    }
    return trim_addr(raw);
}

struct WinIo {
    int instance = 0;
    void open_slot() { rejoin::open_slot(instance); }
    bool has_slot() const { return g_slot != INVALID_HANDLE_VALUE; }
    SlotResult read_slot(uint64_t pair, uint64_t legacy_pair = 0) { return rejoin::read_slot(pair, legacy_pair); }
    bool write_slot(uint64_t token, uint64_t pair) { return rejoin::write_slot(token, pair); }
    DiskRead disk_load(KeptFile& out) { return rejoin::disk_load(out); }
    bool disk_put(const std::string& host, const std::string& name, uint64_t token)
    {
        return rejoin::disk_put(host, name, token);
    }
    uint64_t fresh() { return rejoin::fresh(); }
    int64_t now_unix() const { return rejoin::now_unix(); }
};

static bool g_other; // tests (BUG-1107): this join comes as another game (see rejoin.h)

void test_other(bool on) { g_other = on; }
bool test_other_on() { return g_other; }

std::string canonical_host(const std::string& raw) { return canonical_addr(raw); }

std::string profile_tag(int instance)
{
    wchar_t p[MAX_PATH] = {};
    uint64_t h = 0xCBF29CE484222325ull;
    auto mix = [&h](uint8_t b) {
        h ^= b;
        h *= 0x100000001B3ull;
    };
    for (int i = 0; i < 4; ++i)
        mix((uint8_t)((uint32_t)instance >> (8 * i)));
    if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p))) {
        for (const wchar_t* q = p; *q; ++q) {
            mix((uint8_t)(*q & 0xFF));
            mix((uint8_t)((*q >> 8) & 0xFF));
        }
    }
    char buf[24];
    snprintf(buf, sizeof buf, "%016llx", (unsigned long long)h);
    return buf;
}

JoinLookup lookup_token_for_join(int instance, const std::string& host, const std::string& name)
{
    WinIo io{instance};
    return g_state.lookup_join(io, host, trim_addr(host), canonical_addr(host), name, g_other, g_disk_fix);
}

uint64_t token_for_join(int instance, const std::string& host, const std::string& name)
{
    return lookup_token_for_join(instance, host, name).token;
}

void clear(bool keep)
{
    WinIo io{0};
    g_state.clear(io, keep, g_disk_fix);
}

void shutdown(bool keep)
{
    clear(keep); // BUG-1135: a game closed in a session keeps its token for that host and name like a leave
    g_state.reset_process();
    if (g_slot != INVALID_HANDLE_VALUE)
        CloseHandle(g_slot);
    g_slot = INVALID_HANDLE_VALUE;
    g_kept_path.clear();
    g_tried = false;
    g_path_unavailable = false;
}

} // namespace rejoin
