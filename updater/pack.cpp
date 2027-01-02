#include "pack.h"

#include <algorithm>
#include <cctype>
#include <cstring>

#include "../mods/coop/fix_switch.h"
#include "../sdk/include/sc_crypto.hpp"
#include "sha256.h"

namespace upd {

FIX_SWITCH(g_path_fix); // update.paths, BUG-0242: one canonical path for the path and duplicate checks

static std::string lower(const std::string& s)
{
    std::string o = s;
    for (auto& c : o)
        c = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c;
    return o;
}

static bool ends_with(const std::string& s, const char* t)
{
    size_t k = strlen(t);
    return s.size() >= k && s.compare(s.size() - k, k, t) == 0;
}

// a DOS device name ("con", "nul.txt", "com1", ...): opens a device, not a file
static bool device_name(const std::string& part_lower)
{
    std::string b = part_lower.substr(0, part_lower.find('.'));
    static const char* const dev[] = {"con", "prn", "aux", "nul", "conin$", "conout$"};
    for (auto* d : dev)
        if (b == d)
            return true;
    if (b.size() == 4 && (b.rfind("com", 0) == 0 || b.rfind("lpt", 0) == 0) && b[3] >= '0' && b[3] <= '9')
        return true;
    return false;
}

static bool allowed_path_old(const std::string& path);

std::string canonical_path(const std::string& path)
{
    if (!allowed_path_old(path))
        return {};
    std::string l = lower(path);
    // BUG-0242: Windows strips a trailing dot of a name ("coop.dll." is coop.dll): refused, no real
    // pack has one. Device names and the updater's own working names are refused too.
    size_t start = 0;
    while (start <= l.size()) {
        size_t end = l.find('/', start);
        if (end == std::string::npos)
            end = l.size();
        std::string part = l.substr(start, end - start);
        if (part.back() == '.' || device_name(part))
            return {};
        start = end + 1;
    }
    if (ends_with(l, ".new") || ends_with(l, ".sporecoop-old") || ends_with(l, ".old") ||
        l.find(".sporecoop-tmp") != std::string::npos || l == "sporebinep1/mods/sporecoop.pending")
        return {};
    return l;
}

bool allowed_path(const std::string& path)
{
    if (g_path_fix)
        return !canonical_path(path).empty();
    return allowed_path_old(path);
}

static bool is_bundled_compathub_path(const std::string& path)
{
    return path == "SporebinEP1/mods/coop_mods/sporecoop.compathub/compathub.dll" ||
           path == "SporebinEP1/mods/coop_mods/sporecoop.compathub/mod.json";
}

static bool allowed_path_old(const std::string& path)
{
    if (path.empty() || path.size() > 200 || path.find('\\') != std::string::npos ||
        path.find(':') != std::string::npos || path[0] == '/')
        return false;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos)
            end = path.size();
        std::string part = path.substr(start, end - start);
        if (part.empty() || part == "." || part == "..")
            return false;
        for (unsigned char c : part)
            if (!(isalnum(c) || c == '_' || c == '-' || c == '.'))
                return false;
        start = end + 1;
    }
    if (path == "SporebinEP1/steam_api.dll" || path == "SporebinEP1/sporekit.dll" ||
        path == "Data/SporeCoop.package")
        return true;
    if (path.rfind("SporebinEP1/mods/", 0) != 0)
        return false;
    // Allowlist only the two exact bundled CompatHub files under coop_mods/; reject any other
    // third-party or arbitrary coop_mods/ path (case-insensitively on Windows).
    std::string l = lower(path);
    if (l == "sporebinep1/mods/coop_mods" || l.rfind("sporebinep1/mods/coop_mods/", 0) == 0)
        return is_bundled_compathub_path(path);
    return true;
}

FIX_SWITCH(g_dup_fix); // update.dup, BUG-0089: a pack with the same path twice is refused

static std::string fold(const std::string& s)
{
    std::string o = s;
    for (auto& c : o)
        c = c >= 'A' && c <= 'Z' ? (char)(c - 'A' + 'a') : c == '\\' ? '/' : c;
    return o;
}

std::string duplicate_path(const std::vector<PackFile>& files)
{
    for (size_t i = 0; i < files.size(); i++)
        for (size_t k = 0; k < i; k++)
            if (g_path_fix ? canonical_path(files[i].path) == canonical_path(files[k].path) &&
                                 !canonical_path(files[i].path).empty()
                           : fold(files[i].path) == fold(files[k].path))
                return files[i].path;
    return {};
}

namespace {

struct In {
    const std::vector<uint8_t>& b;
    size_t o = 0;
    bool ok = true;
    bool need(size_t n)
    {
        if (!ok || o + n > b.size() || o + n < o)
            ok = false;
        return ok;
    }
    uint32_t u32()
    {
        if (!need(4))
            return 0;
        uint32_t v = b[o] | b[o + 1] << 8 | b[o + 2] << 16 | (uint32_t)b[o + 3] << 24;
        o += 4;
        return v;
    }
    uint16_t u16()
    {
        if (!need(2))
            return 0;
        uint16_t v = (uint16_t)(b[o] | b[o + 1] << 8);
        o += 2;
        return v;
    }
    std::string str16()
    {
        uint16_t n = u16();
        if (!need(n))
            return {};
        std::string s((const char*)b.data() + o, n);
        o += n;
        return s;
    }
};

void put_u32(std::vector<uint8_t>& o, uint32_t v)
{
    for (int i = 0; i < 4; i++)
        o.push_back((uint8_t)(v >> (8 * i)));
}

void put_str16(std::vector<uint8_t>& o, const std::string& s)
{
    o.push_back((uint8_t)s.size());
    o.push_back((uint8_t)(s.size() >> 8));
    o.insert(o.end(), s.begin(), s.end());
}

} // namespace

bool parse_pack(const std::vector<uint8_t>& bytes, Pack& out, std::string& err)
{
    out = Pack{};
    In in{bytes};
    if (!in.need(4) || memcmp(bytes.data(), "SCUP", 4) != 0) {
        err = "not a SporeCoop update pack";
        return false;
    }
    in.o = 4;
    if (in.u32() != 1) {
        err = "unknown pack format";
        return false;
    }
    out.version = in.str16();
    uint32_t count = in.u32();
    if (!in.ok || count == 0 || count > 256) {
        err = "bad pack header";
        return false;
    }
    struct Head {
        std::string path;
        uint8_t flags;
        uint32_t size;
        std::string sha;
    };
    std::vector<Head> heads;
    uint64_t total = 0;
    for (uint32_t i = 0; i < count && in.ok; i++) {
        Head h;
        h.path = in.str16();
        h.flags = in.need(1) ? bytes[in.o++] : 0;
        h.size = in.u32();
        if (in.need(32)) {
            static const char* hx = "0123456789abcdef";
            for (int k = 0; k < 32; k++) {
                h.sha += hx[bytes[in.o + k] >> 4];
                h.sha += hx[bytes[in.o + k] & 15];
            }
            in.o += 32;
        }
        total += h.size;
        if (!allowed_path(h.path)) {
            err = "pack writes outside the mod's files: " + h.path;
            return false;
        }
        heads.push_back(h);
    }
    if (!in.ok || total > (64u << 20) || in.o + total != bytes.size()) {
        err = "pack is truncated or too big";
        return false;
    }
    for (auto& h : heads) {
        PackFile f;
        f.path = h.path;
        f.flags = h.flags;
        f.data.assign(bytes.begin() + in.o, bytes.begin() + in.o + h.size);
        in.o += h.size;
        if (sha256_hex(f.data) != h.sha) {
            err = "damaged file in the pack: " + h.path;
            return false;
        }
        out.files.push_back(std::move(f));
    }
    if (std::string d = g_dup_fix ? duplicate_path(out.files) : std::string(); !d.empty()) {
        err = "the pack lists a file twice: " + d;
        out = Pack{};
        return false;
    }
    return true;
}

std::vector<uint8_t> write_pack(const Pack& p)
{
    std::vector<uint8_t> o = {'S', 'C', 'U', 'P'};
    put_u32(o, 1);
    put_str16(o, p.version);
    put_u32(o, (uint32_t)p.files.size());
    for (auto& f : p.files) {
        put_str16(o, f.path);
        o.push_back(f.flags);
        put_u32(o, (uint32_t)f.data.size());
        std::string h = sha256_hex(f.data);
        for (int k = 0; k < 32; k++)
            o.push_back((uint8_t)std::stoi(h.substr(k * 2, 2), nullptr, 16));
    }
    for (auto& f : p.files)
        o.insert(o.end(), f.data.begin(), f.data.end());
    return o;
}

bool g_pick_fix = true;         // not a lab switch: setup only (BUG-0093, net_tests --old)
bool g_release_lock_fix = true; // not a lab switch: setup only (BUG-0077, release_tsan --old)
bool g_release_merge_fix = true; // not a lab switch: setup only (BUG-0244, release_tsan --old-merge)

std::string pack_version_of(const std::string& path)
{
    size_t slash = path.find_last_of("\\/");
    std::string n = slash == std::string::npos ? path : path.substr(slash + 1);
    for (auto& c : n)
        c = (char)tolower((unsigned char)c);
    const std::string pre = "sporecoop-", suf = ".pack";
    if (n.size() <= pre.size() + suf.size() || n.compare(0, pre.size(), pre) != 0 ||
        n.compare(n.size() - suf.size(), suf.size(), suf) != 0)
        return {};
    std::string v = n.substr(pre.size(), n.size() - pre.size() - suf.size());
    if (v.empty() || !isdigit((unsigned char)(v[0] == 'v' ? (v.size() > 1 ? v[1] : 'x') : v[0])))
        return {};
    return v;
}

std::string pick_pack(const std::vector<std::string>& names)
{
    std::string best, best_v;
    for (auto& n : names) {
        std::string v = pack_version_of(n);
        if (v.empty())
            continue;
        if (!g_pick_fix) // the old choice: the first one listed
            return n;
        if (best.empty() || compare_versions(v, best_v) > 0) {
            best = n;
            best_v = v;
        }
    }
    return best;
}

static bool all_ascii_digits(const std::string& s)
{
    if (s.empty())
        return false;
    for (unsigned char c : s)
        if (!isdigit(c))
            return false;
    return true;
}

static int compare_numeric_id(const std::string& a, const std::string& b)
{
    size_t ia = 0, ib = 0;
    while (ia + 1 < a.size() && a[ia] == '0')
        ia++;
    while (ib + 1 < b.size() && b[ib] == '0')
        ib++;
    size_t la = a.size() - ia, lb = b.size() - ib;
    if (la != lb)
        return la < lb ? -1 : 1;
    int c = a.compare(ia, la, b, ib, lb);
    return c < 0 ? -1 : c > 0 ? 1 : 0;
}

static int compare_ascii_ci(const std::string& a, const std::string& b)
{
    size_t n = a.size() < b.size() ? a.size() : b.size();
    for (size_t i = 0; i < n; i++) {
        int ca = tolower((unsigned char)a[i]);
        int cb = tolower((unsigned char)b[i]);
        if (ca != cb)
            return ca < cb ? -1 : 1;
    }
    return a.size() < b.size() ? -1 : a.size() > b.size() ? 1 : 0;
}

static std::vector<std::string> split_dots(const std::string& s)
{
    std::vector<std::string> out;
    size_t i = 0;
    while (i <= s.size()) {
        size_t dot = s.find('.', i);
        if (dot == std::string::npos) {
            out.push_back(s.substr(i));
            break;
        }
        out.push_back(s.substr(i, dot - i));
        i = dot + 1;
    }
    return out;
}

int compare_versions(const std::string& a, const std::string& b)
{
    struct Parsed {
        uint64_t num[4] = {0, 0, 0, 0};
        std::string pre;
    };
    auto parse = [](std::string s) {
        Parsed out;
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
            s.erase(0, 1);
        size_t plus = s.find('+');
        if (plus != std::string::npos)
            s.resize(plus); // SemVer build metadata does not affect precedence
        size_t dash = s.find('-');
        std::string core = dash == std::string::npos ? s : s.substr(0, dash);
        if (dash != std::string::npos && dash + 1 < s.size())
            out.pre = s.substr(dash + 1);
        size_t i = 0, idx = 0;
        while (i < core.size() && idx < 4) {
            uint64_t n = 0;
            bool any = false;
            while (i < core.size() && isdigit((unsigned char)core[i])) {
                if (n < 1000000000ull)
                    n = n * 10 + (uint64_t)(core[i] - '0');
                i++;
                any = true;
            }
            out.num[idx++] = any ? n : 0;
            if (i < core.size() && core[i] == '.')
                i++;
            else
                break;
        }
        return out;
    };
    Parsed x = parse(a), y = parse(b);
    for (int i = 0; i < 4; i++)
        if (x.num[i] != y.num[i])
            return x.num[i] < y.num[i] ? -1 : 1;
    if (x.pre.empty() && y.pre.empty())
        return 0;
    if (x.pre.empty() != y.pre.empty())
        return x.pre.empty() ? 1 : -1; // final release > prerelease
    std::vector<std::string> px = split_dots(x.pre), py = split_dots(y.pre);
    size_t n = px.size() < py.size() ? px.size() : py.size();
    for (size_t i = 0; i < n; i++) {
        bool dx = all_ascii_digits(px[i]), dy = all_ascii_digits(py[i]);
        int c = 0;
        if (dx && dy)
            c = compare_numeric_id(px[i], py[i]);
        else if (dx != dy)
            c = dx ? -1 : 1; // SemVer: numeric identifiers have lower precedence than non-numeric
        else
            c = compare_ascii_ci(px[i], py[i]);
        if (c != 0)
            return c;
    }
    return px.size() < py.size() ? -1 : px.size() > py.size() ? 1 : 0;
}

bool is_prerelease_version(const std::string& version)
{
    std::string s = version;
    if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
        s.erase(0, 1);
    size_t plus = s.find('+');
    if (plus != std::string::npos)
        s.resize(plus);
    size_t dash = s.find('-');
    return dash != std::string::npos && dash + 1 < s.size();
}

namespace {

constexpr const char* kDefaultDownloadPrefix = "https://github.com/WoodyWizard/SporeCoop/releases/download/";

bool ieq_ascii(const std::string& a, const std::string& b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); i++)
        if (tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
            return false;
    return true;
}

bool ieq_ascii_n(const std::string& s, size_t pos, const std::string& pat)
{
    if (pos > s.size() || s.size() - pos < pat.size())
        return false;
    for (size_t i = 0; i < pat.size(); i++)
        if (tolower((unsigned char)s[pos + i]) != tolower((unsigned char)pat[i]))
            return false;
    return true;
}

bool valid_repo_slug(const std::string& repo)
{
    size_t slash = repo.find('/');
    if (slash == std::string::npos || slash == 0 || slash + 1 >= repo.size() ||
        repo.find('/', slash + 1) != std::string::npos)
        return false;
    for (char c : repo)
        if (!isalnum((unsigned char)c) && c != '-' && c != '_' && c != '.' && c != '/')
            return false;
    return true;
}

void skip_ws(const std::string& j, size_t& i)
{
    while (i < j.size() && (j[i] == ' ' || j[i] == '\t' || j[i] == '\r' || j[i] == '\n'))
        i++;
}

int hex_val(char c)
{
    if (c >= '0' && c <= '9')
        return c - '0';
    if (c >= 'a' && c <= 'f')
        return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F')
        return 10 + (c - 'A');
    return -1;
}

bool read_json_string(const std::string& j, size_t& i, std::string& out)
{
    out.clear();
    if (i >= j.size() || j[i] != '"')
        return false;
    i++;
    while (i < j.size()) {
        char c = j[i++];
        if (c == '"')
            return true;
        if (c == '\\') {
            if (i >= j.size())
                return false;
            char e = j[i++];
            switch (e) {
            case '"':
            case '\\':
            case '/':
                out.push_back(e);
                break;
            case 'b':
                out.push_back('\b');
                break;
            case 'f':
                out.push_back('\f');
                break;
            case 'n':
                out.push_back('\n');
                break;
            case 'r':
                out.push_back('\r');
                break;
            case 't':
                out.push_back('\t');
                break;
            case 'u': {
                if (j.size() - i < 4)
                    return false;
                int h0 = hex_val(j[i]), h1 = hex_val(j[i + 1]), h2 = hex_val(j[i + 2]), h3 = hex_val(j[i + 3]);
                if (h0 < 0 || h1 < 0 || h2 < 0 || h3 < 0)
                    return false;
                unsigned cp = (unsigned)((h0 << 12) | (h1 << 8) | (h2 << 4) | h3);
                i += 4;
                if (cp < 0x80)
                    out.push_back((char)cp);
                else if (cp < 0x800) {
                    out.push_back((char)(0xC0 | (cp >> 6)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                } else {
                    out.push_back((char)(0xE0 | (cp >> 12)));
                    out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
                    out.push_back((char)(0x80 | (cp & 0x3F)));
                }
                break;
            }
            default:
                out.push_back(e);
                break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool skip_json_value(const std::string& j, size_t& i, int depth)
{
    if (depth > 64)
        return false;
    skip_ws(j, i);
    if (i >= j.size())
        return false;
    char c = j[i];
    if (c == '"') {
        std::string tmp;
        return read_json_string(j, i, tmp);
    }
    if (c == '{') {
        i++;
        skip_ws(j, i);
        if (i < j.size() && j[i] == '}') {
            i++;
            return true;
        }
        while (i < j.size()) {
            skip_ws(j, i);
            std::string k;
            if (!read_json_string(j, i, k))
                return false;
            skip_ws(j, i);
            if (i >= j.size() || j[i] != ':')
                return false;
            i++;
            if (!skip_json_value(j, i, depth + 1))
                return false;
            skip_ws(j, i);
            if (i >= j.size())
                return false;
            if (j[i] == ',') {
                i++;
                continue;
            }
            if (j[i] == '}') {
                i++;
                return true;
            }
            return false;
        }
        return false;
    }
    if (c == '[') {
        i++;
        skip_ws(j, i);
        if (i < j.size() && j[i] == ']') {
            i++;
            return true;
        }
        while (i < j.size()) {
            if (!skip_json_value(j, i, depth + 1))
                return false;
            skip_ws(j, i);
            if (i >= j.size())
                return false;
            if (j[i] == ',') {
                i++;
                continue;
            }
            if (j[i] == ']') {
                i++;
                return true;
            }
            return false;
        }
        return false;
    }
    size_t start = i;
    while (i < j.size()) {
        char p = j[i];
        if (p == ' ' || p == '\t' || p == '\r' || p == '\n' || p == ',' || p == '}' || p == ']')
            break;
        i++;
    }
    return i > start;
}

bool read_json_bool(const std::string& j, size_t& i, bool& val)
{
    skip_ws(j, i);
    if (j.compare(i, 4, "true") == 0) {
        size_t e = i + 4;
        if (e == j.size() || j[e] == ' ' || j[e] == '\t' || j[e] == '\r' || j[e] == '\n' || j[e] == ',' ||
            j[e] == '}' || j[e] == ']') {
            val = true;
            i = e;
            return true;
        }
    }
    if (j.compare(i, 5, "false") == 0) {
        size_t e = i + 5;
        if (e == j.size() || j[e] == ' ' || j[e] == '\t' || j[e] == '\r' || j[e] == '\n' || j[e] == ',' ||
            j[e] == '}' || j[e] == ']') {
            val = false;
            i = e;
            return true;
        }
    }
    return false;
}

// true when a top-level JSON key of `obj` (a single "{ ... }" object) has boolean value `true`
bool json_top_bool(const std::string& obj, const std::string& key)
{
    size_t i = 0;
    skip_ws(obj, i);
    if (i >= obj.size() || obj[i] != '{')
        return false;
    i++;
    skip_ws(obj, i);
    if (i < obj.size() && obj[i] == '}')
        return false;
    while (i < obj.size()) {
        skip_ws(obj, i);
        std::string k;
        if (!read_json_string(obj, i, k))
            return false;
        skip_ws(obj, i);
        if (i >= obj.size() || obj[i] != ':')
            return false;
        i++;
        skip_ws(obj, i);
        if (k == key) {
            bool b = false;
            return read_json_bool(obj, i, b) && b;
        }
        if (!skip_json_value(obj, i, 1))
            return false;
        skip_ws(obj, i);
        if (i >= obj.size() || obj[i] != ',')
            break;
        i++;
    }
    return false;
}

bool plain_numeric_ver(const std::string& v)
{
    bool digit = false;
    for (char c : v) {
        if (isdigit((unsigned char)c))
            digit = true;
        else if (c != '.')
            return false;
    }
    return digit;
}

// Extract the path portion after scheme://host[:port] from an http(s) URL (e.g. "/O/R/releases")
std::string url_path_of(const std::string& u)
{
    size_t p = std::string::npos;
    if (u.rfind("https://", 0) == 0)
        p = u.find('/', 8);
    else if (u.rfind("http://", 0) == 0)
        p = u.find('/', 7);
    if (p == std::string::npos)
        return {};
    return u.substr(p);
}

} // namespace

std::string download_url_prefix(const std::string& api_url)
{
    if (api_url.rfind("http://127.0.0.1:", 0) == 0) {
        size_t i = 17;
        while (i < api_url.size() && isdigit((unsigned char)api_url[i]))
            i++;
        if (i == 17 || (i < api_url.size() && api_url[i] != '/'))
            return {};
        return api_url.substr(0, i) + "/";
    }
    const std::string gh = "https://api.github.com/repos/";
    if (api_url.rfind(gh, 0) == 0) {
        size_t rel_pos = api_url.find("/releases", gh.size());
        if (rel_pos == std::string::npos)
            return {};
        size_t after = rel_pos + 9;
        if (after < api_url.size() && api_url[after] != '/' && api_url[after] != '?')
            return {};
        std::string repo = api_url.substr(gh.size(), rel_pos - gh.size());
        if (!valid_repo_slug(repo))
            return {};
        return "https://github.com/" + repo + "/releases/download/";
    }
    return {};
}

bool allowed_download_url(const std::string& url, const std::string& api_url)
{
    if (url.empty() || url.find("..") != std::string::npos)
        return false;
    for (unsigned char c : url)
        if (c <= 0x20 || c >= 0x7F)
            return false;
    std::string prefix = api_url.empty() ? std::string(kDefaultDownloadPrefix) : download_url_prefix(api_url);
    if (prefix.empty() || url.size() <= prefix.size())
        return false;
    if (prefix.rfind("http://127.0.0.1:", 0) == 0)
        return url.compare(0, prefix.size(), prefix) == 0;
    // https://github.com/<O>/<R>/releases/download/: exact scheme+host, case-insensitive repo slug
    const std::string host = "https://github.com/";
    if (prefix.rfind(host, 0) != 0 || url.rfind(host, 0) != 0)
        return false;
    return ieq_ascii_n(url, host.size(), prefix.substr(host.size()));
}

bool parse_release(const std::string& json, Release& result, const std::string& api_url)
{
    result = Release{};
    Release out;
    size_t i = 0;
    skip_ws(json, i);
    if (i >= json.size() || json[i] != '{')
        return false;
    i++;
    skip_ws(json, i);
    if (i < json.size() && json[i] == '}')
        return false;
    while (i < json.size()) {
        skip_ws(json, i);
        std::string key;
        if (!read_json_string(json, i, key))
            return false;
        skip_ws(json, i);
        if (i >= json.size() || json[i] != ':')
            return false;
        i++;
        skip_ws(json, i);
        if (i >= json.size())
            return false;
        if (key == "tag_name" && json[i] == '"') {
            if (!read_json_string(json, i, out.tag))
                return false;
        } else if (key == "html_url" && json[i] == '"') {
            if (!read_json_string(json, i, out.page_url))
                return false;
        } else if (key == "prerelease") {
            bool b = false;
            if (read_json_bool(json, i, b))
                out.prerelease = b;
            else if (!skip_json_value(json, i, 1))
                return false;
        } else if (key == "assets" && json[i] == '[') {
            i++;
            skip_ws(json, i);
            if (i < json.size() && json[i] == ']') {
                i++;
            } else {
                while (i < json.size()) {
                    skip_ws(json, i);
                    if (i < json.size() && json[i] == '{') {
                        i++;
                        skip_ws(json, i);
                        if (i < json.size() && json[i] == '}') {
                            i++;
                        } else {
                            while (i < json.size()) {
                                skip_ws(json, i);
                                std::string ak;
                                if (!read_json_string(json, i, ak))
                                    return false;
                                skip_ws(json, i);
                                if (i >= json.size() || json[i] != ':')
                                    return false;
                                i++;
                                skip_ws(json, i);
                                if (ak == "browser_download_url" && i < json.size() && json[i] == '"') {
                                    std::string url;
                                    if (!read_json_string(json, i, url))
                                        return false;
                                    if (allowed_download_url(url, api_url)) {
                                        size_t sl = url.find_last_of('/');
                                        std::string name = sl == std::string::npos ? url : url.substr(sl + 1);
                                        if (name.size() > 5 && name.compare(name.size() - 5, 5, ".pack") == 0)
                                            out.pack_url = url;
                                        else if (name == "SHA256SUMS.txt")
                                            out.sums_url = url;
                                        else if (name == "SporeCoopSetup.exe")
                                            out.setup_url = url;
                                    }
                                } else {
                                    if (!skip_json_value(json, i, 2))
                                        return false;
                                }
                                skip_ws(json, i);
                                if (i >= json.size())
                                    return false;
                                if (json[i] == ',') {
                                    i++;
                                    continue;
                                }
                                if (json[i] == '}') {
                                    i++;
                                    break;
                                }
                                return false;
                            }
                        }
                    } else if (!skip_json_value(json, i, 2)) {
                        return false;
                    }
                    skip_ws(json, i);
                    if (i >= json.size())
                        return false;
                    if (json[i] == ',') {
                        i++;
                        continue;
                    }
                    if (json[i] == ']') {
                        i++;
                        break;
                    }
                    return false;
                }
            }
        } else {
            if (!skip_json_value(json, i, 1))
                return false;
        }
        skip_ws(json, i);
        if (i >= json.size())
            return false;
        if (json[i] == ',') {
            i++;
            continue;
        }
        if (json[i++] != '}')
            return false;
        skip_ws(json, i);
        if (i != json.size() || out.tag.empty())
            return false;
        out.version = out.tag[0] == 'v' || out.tag[0] == 'V' ? out.tag.substr(1) : out.tag;
        if (out.version.empty())
            return false;
        result = std::move(out);
        return true;
    }
    return false;
}

bool parse_releases(const std::string& json, std::vector<Release>& out, const std::string& api_url)
{
    out.clear();
    size_t i = 0;
    skip_ws(json, i);
    if (i >= json.size() || json[i++] != '[')
        return false;
    // Publish only a complete response, even if the first few entries were installable.
    std::vector<Release> releases;
    for (;;) {
        skip_ws(json, i);
        size_t start = i;
        if (!skip_json_value(json, i, 1))
            return false;
        if (json[start] == '{' && releases.size() < 64) {
            std::string obj = json.substr(start, i - start);
            Release r;
            if (!json_top_bool(obj, "draft") && parse_release(obj, r, api_url) &&
                !r.pack_url.empty() && !r.sums_url.empty()) {
                bool dup = false;
                for (const auto& x : releases)
                    if (ieq_ascii(x.version, r.version)) {
                        dup = true;
                        break;
                    }
                if (!dup)
                    releases.push_back(std::move(r));
            }
        }
        skip_ws(json, i);
        if (i >= json.size())
            return false;
        char delim = json[i++];
        if (delim == ']')
            break;
        if (delim != ',')
            return false;
    }
    skip_ws(json, i);
    if (i != json.size() || releases.empty())
        return false;
    out = std::move(releases);
    return true;
}

std::string releases_api_url(const std::string& api_url)
{
    const std::string tail = "/releases/latest";
    if (api_url.size() <= tail.size() || api_url.compare(api_url.size() - tail.size(), tail.size(), tail) != 0)
        return {};
    return api_url.substr(0, api_url.size() - 7) + "?per_page=30"; // replace "/latest" with "?per_page=30"
}

std::string web_releases_atom_url(const std::string& api_url)
{
    std::string web = web_latest_url(api_url);
    const std::string tail = "/latest";
    if (web.size() <= tail.size() || web.compare(web.size() - tail.size(), tail.size(), tail) != 0)
        return {};
    return web.substr(0, web.size() - tail.size()) + ".atom";
}

// Find next occurrence of ASCII case-insensitive needle in hay starting at pos
static size_t find_ci(const std::string& hay, const std::string& needle, size_t pos)
{
    if (needle.empty() || pos >= hay.size() || hay.size() - pos < needle.size())
        return std::string::npos;
    for (size_t i = pos; i + needle.size() <= hay.size(); i++)
        if (ieq_ascii_n(hay, i, needle))
            return i;
    return std::string::npos;
}

static bool tag_boundary(char c)
{
    return c == '>' || c == '/' || c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// XML allows '>' in quoted values but never a literal '<' inside a tag.
static size_t tag_end(const std::string& xml, size_t start)
{
    char quote = 0;
    for (size_t i = start; i < xml.size(); ++i) {
        char c = xml[i];
        if (c == '<')
            break;
        if (quote) {
            if (c == quote)
                quote = 0;
        } else if (c == '"' || c == '\'') {
            quote = c;
        } else if (c == '>') {
            return i;
        }
    }
    return std::string::npos;
}

bool parse_releases_atom(const std::string& web_latest, const std::string& response, std::vector<Release>& out)
{
    out.clear();
    // Hide literal tags before looking for the feed terminator or extracting
    // entries. Check the whole response even when the release list fills up.
    std::string atom_xml = response;
    bool in_entry = false;
    for (size_t pos = 0; (pos = atom_xml.find('<', pos)) != std::string::npos;) {
        bool comment = atom_xml.compare(pos, 4, "<!--") == 0;
        if (comment || atom_xml.compare(pos, 9, "<![CDATA[") == 0) {
            size_t close = atom_xml.find(comment ? "-->" : "]]>", pos + (comment ? 4 : 9));
            if (close == std::string::npos)
                return false;
            atom_xml.replace(pos, close + 3 - pos, close + 3 - pos, ' ');
            pos = close + 3;
            continue;
        }
        size_t gt = tag_end(atom_xml, pos + 1);
        if (gt == std::string::npos)
            return false;
        if (ieq_ascii_n(atom_xml, pos, "<entry") && tag_boundary(atom_xml[pos + 6])) {
            if (in_entry)
                return false;
            if (atom_xml[gt - 1] == '/')
                atom_xml.replace(pos, gt + 1 - pos, gt + 1 - pos, ' ');
            else
                in_entry = true;
        } else if (ieq_ascii_n(atom_xml, pos, "</entry>")) {
            if (!in_entry)
                return false;
            in_entry = false;
        } else if (ieq_ascii_n(atom_xml, pos, "</feed>") && in_entry) {
            return false;
        }
        pos = gt + 1;
    }
    if (in_entry)
        return false;
    // A truncated feed can end after a complete prerelease. Let the caller try /latest.
    const size_t end = atom_xml.find_last_not_of(" \r\n\t");
    if (end == std::string::npos || end < 6 || atom_xml.compare(end - 6, 7, "</feed>") != 0)
        return false;
    const std::string latest = "/latest";
    if (web_latest.size() <= latest.size() ||
        web_latest.compare(web_latest.size() - latest.size(), latest.size(), latest) != 0)
        return false;
    std::string base = web_latest.substr(0, web_latest.size() - latest.size()); // ".../O/R/releases"
    std::string repo_path = url_path_of(base);
    if (repo_path.empty())
        return false;
    std::string origin = base.substr(0, base.size() - repo_path.size());
    std::string abs_tag_rest = repo_path + "/tag/";

    size_t pos = 0;
    while (pos < atom_xml.size() && out.size() < 64) {
        size_t es = find_ci(atom_xml, "<entry", pos);
        if (es == std::string::npos)
            break;
        size_t after_tag = es + 6;
        if (after_tag >= atom_xml.size() || !tag_boundary(atom_xml[after_tag])) {
            pos = after_tag;
            continue;
        }
        size_t open_end = tag_end(atom_xml, after_tag);
        if (open_end == std::string::npos)
            break;
        size_t ee = find_ci(atom_xml, "</entry>", open_end + 1);
        if (ee == std::string::npos)
            break;
        // Scan tags strictly inside this <entry>, skipping <content> and <summary> blocks (BUG-1764)
        size_t p = open_end + 1;
        while (p < ee && out.size() < 64) {
            size_t lt = atom_xml.find('<', p);
            if (lt == std::string::npos || lt >= ee)
                break;
            if (ieq_ascii_n(atom_xml, lt, "<content") && lt + 8 < ee && tag_boundary(atom_xml[lt + 8])) {
                size_t ce = find_ci(atom_xml, "</content>", lt + 8);
                p = (ce == std::string::npos || ce >= ee) ? ee : ce + 10;
                continue;
            }
            if (ieq_ascii_n(atom_xml, lt, "<summary") && lt + 8 < ee && tag_boundary(atom_xml[lt + 8])) {
                size_t ce = find_ci(atom_xml, "</summary>", lt + 8);
                p = (ce == std::string::npos || ce >= ee) ? ee : ce + 10;
                continue;
            }
            size_t gt = tag_end(atom_xml, lt + 1);
            if (gt >= ee)
                break;
            if (ieq_ascii_n(atom_xml, lt, "<link") && lt + 5 < gt && tag_boundary(atom_xml[lt + 5])) {
                // Parse href attribute inside <link ...>
                size_t a = lt + 5;
                while (a < gt) {
                    while (a < gt && (atom_xml[a] == ' ' || atom_xml[a] == '\t' || atom_xml[a] == '\r' ||
                                      atom_xml[a] == '\n' || atom_xml[a] == '/'))
                        a++;
                    size_t ns = a;
                    while (a < gt && atom_xml[a] != '=' && atom_xml[a] != ' ' && atom_xml[a] != '\t' &&
                           atom_xml[a] != '\r' && atom_xml[a] != '\n' && atom_xml[a] != '/')
                        a++;
                    std::string aname = atom_xml.substr(ns, a - ns);
                    while (a < gt && (atom_xml[a] == ' ' || atom_xml[a] == '\t' || atom_xml[a] == '\r' || atom_xml[a] == '\n'))
                        a++;
                    std::string aval;
                    if (a < gt && atom_xml[a] == '=') {
                        a++;
                        while (a < gt && (atom_xml[a] == ' ' || atom_xml[a] == '\t' || atom_xml[a] == '\r' || atom_xml[a] == '\n'))
                            a++;
                        if (a < gt && (atom_xml[a] == '"' || atom_xml[a] == '\'')) {
                            char aq = atom_xml[a++];
                            size_t vs = a;
                            while (a < gt && atom_xml[a] != aq)
                                a++;
                            aval = atom_xml.substr(vs, a - vs);
                            if (a < gt)
                                a++;
                        }
                    }
                    if (ieq_ascii(aname, "href") && !aval.empty()) {
                        bool same_repo =
                            (aval.compare(0, origin.size(), origin) == 0 && ieq_ascii_n(aval, origin.size(), abs_tag_rest)) ||
                            ieq_ascii_n(aval, 0, abs_tag_rest);
                        if (same_repo) {
                            Release r;
                            if (release_from_redirect(web_latest, aval, r)) {
                                r.unverified_stable = true;
                                if (is_prerelease_version(r.version))
                                    r.prerelease = true;
                                bool dup = false;
                                for (const auto& x : out)
                                    if (ieq_ascii(x.version, r.version)) {
                                        dup = true;
                                        break;
                                    }
                                if (!dup)
                                    out.push_back(std::move(r));
                            }
                        }
                    }
                }
            }
            p = gt + 1;
        }
        pos = ee + 8;
    }
    return !out.empty();
}

void reconcile_atom_releases(std::vector<Release>& out, const Release* latest_rel)
{
    if (latest_rel && !latest_rel->version.empty()) {
        Release existing;
        if (!find_release(out, latest_rel->version, existing)) {
            Release stable = *latest_rel;
            stable.prerelease = false;
            stable.unverified_stable = false;
            out.push_back(std::move(stable));
        }
        for (auto& r : out) {
            r.unverified_stable = false;
            if (ieq_ascii(r.version, latest_rel->version) ||
                (!is_prerelease_version(r.version) && compare_versions(r.version, latest_rel->version) == 0)) {
                r.prerelease = false;
            } else if (compare_versions(r.version, latest_rel->version) > 0 || is_prerelease_version(r.version)) {
                r.prerelease = true;
            }
        }
        return;
    }
    for (auto& r : out) {
        r.unverified_stable = true;
        if (is_prerelease_version(r.version))
            r.prerelease = true;
    }
}

const Release* default_stable_release(const std::vector<Release>& list)
{
    for (const auto& r : list)
        if (!r.prerelease && !r.unverified_stable)
            return &r;
    return nullptr;
}

bool version_matches(const std::string& candidate, const std::string& want)
{
    auto strip_v = [](std::string s) {
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
            s.erase(0, 1);
        return s;
    };
    std::string c = strip_v(candidate);
    std::string w = strip_v(want);
    if (c.empty() || w.empty())
        return false;
    if (ieq_ascii(c, w))
        return true;
    return plain_numeric_ver(c) && plain_numeric_ver(w) && compare_versions(c, w) == 0;
}

std::vector<std::string> match_pack_names(const std::vector<std::string>& names, const std::string& want)
{
    std::string w = want;
    if (!w.empty() && (w[0] == 'v' || w[0] == 'V'))
        w.erase(0, 1);
    if (w.empty())
        return {};
    std::vector<std::string> matched;
    for (const auto& n : names) {
        std::string v = pack_version_of(n);
        if (!v.empty() && version_matches(v, w))
            matched.push_back(n);
    }
    auto strip_v = [](std::string s) {
        if (!s.empty() && (s[0] == 'v' || s[0] == 'V'))
            s.erase(0, 1);
        return s;
    };
    std::sort(matched.begin(), matched.end(), [&](const std::string& a, const std::string& b) {
        bool ea = ieq_ascii(strip_v(pack_version_of(a)), w);
        bool eb = ieq_ascii(strip_v(pack_version_of(b)), w);
        if (ea != eb)
            return ea;
        int ci = compare_ascii_ci(a, b);
        if (ci != 0)
            return ci < 0;
        return a < b;
    });
    return matched;
}

std::vector<std::string> sort_pack_names_desc(const std::vector<std::string>& names)
{
    std::vector<std::string> out;
    for (const auto& n : names)
        if (!pack_version_of(n).empty())
            out.push_back(n);
    std::sort(out.begin(), out.end(), [](const std::string& a, const std::string& b) {
        int cmp = compare_versions(pack_version_of(a), pack_version_of(b));
        if (cmp != 0)
            return cmp > 0;
        int ci = compare_ascii_ci(a, b);
        if (ci != 0)
            return ci < 0;
        return a < b;
    });
    return out;
}

bool find_release(const std::vector<Release>& list, const std::string& version, Release& out)
{
    std::string want = version;
    if (!want.empty() && (want[0] == 'v' || want[0] == 'V'))
        want.erase(0, 1);
    if (want.empty())
        return false;
    for (const auto& r : list)
        if (ieq_ascii(r.version, want)) {
            out = r;
            return true;
        }
    if (plain_numeric_ver(want))
        for (const auto& r : list)
            if (plain_numeric_ver(r.version) && compare_versions(r.version, want) == 0) {
                out = r;
                return true;
            }
    return false;
}

std::string web_latest_url(const std::string& api_url)
{
    // the API host's web twin; the local test server (win_tests, update_check.py) answers both
    std::string origin;
    if (api_url.rfind("https://api.github.com/", 0) == 0)
        origin = "https://api.github.com";
    else if (api_url.rfind("http://127.0.0.1:", 0) == 0) {
        size_t i = 17; // after "http://127.0.0.1:"
        while (i < api_url.size() && isdigit((unsigned char)api_url[i]))
            i++;
        if (i == 17)
            return {};
        origin = api_url.substr(0, i);
    } else
        return {};
    // "/repos/O/R/releases/latest" -> "/O/R/releases/latest"
    if (api_url.compare(origin.size(), 7, "/repos/") != 0)
        return {};
    std::string rest = api_url.substr(origin.size() + 6);
    const std::string tail = "/releases/latest";
    if (rest.size() <= tail.size() + 1 || rest.compare(rest.size() - tail.size(), tail.size(), tail) != 0)
        return {};
    std::string repo = rest.substr(1, rest.size() - tail.size() - 1); // "O/R"
    if (!valid_repo_slug(repo))
        return {};
    if (origin == "https://api.github.com")
        origin = "https://github.com";
    return origin + rest;
}

bool release_from_redirect(const std::string& web_latest, const std::string& location, Release& out)
{
    out = Release{};
    const std::string latest = "/latest";
    if (web_latest.size() <= latest.size() ||
        web_latest.compare(web_latest.size() - latest.size(), latest.size(), latest) != 0)
        return false;
    std::string base = web_latest.substr(0, web_latest.size() - latest.size()); // ".../O/R/releases"
    std::string repo_path = url_path_of(base);
    if (repo_path.empty())
        return false;
    std::string loc_path;
    if (!location.empty() && location[0] == '/')
        loc_path = location;
    else
        loc_path = url_path_of(location);
    if (loc_path.empty())
        return false;
    // BUG-1764: require the redirect path to match the expected repo's /<O>/<R>/releases/tag/
    std::string want_prefix = repo_path + "/tag/";
    if (!ieq_ascii_n(loc_path, 0, want_prefix))
        return false;
    std::string tag = loc_path.substr(want_prefix.size());
    size_t end = tag.find_first_of("?#");
    if (end != std::string::npos)
        tag.resize(end);
    // a plain tag only: it becomes part of the download addresses
    if (tag.empty() || tag.size() > 64)
        return false;
    for (char c : tag)
        if (!isalnum((unsigned char)c) && c != '.' && c != '-' && c != '_')
            return false;
    std::string version = tag[0] == 'v' || tag[0] == 'V' ? tag.substr(1) : tag;
    if (version.empty() || !isdigit((unsigned char)version[0]) || version.find("..") != std::string::npos)
        return false;
    std::string dl = base + "/download/" + tag + "/";
    out.tag = tag;
    out.version = version;
    out.page_url = base + "/tag/" + tag;
    out.pack_url = dl + "SporeCoop-" + version + ".pack";
    out.sums_url = dl + "SHA256SUMS.txt";
    out.setup_url = dl + "SporeCoopSetup.exe";
    out.from_web = true;
    return true;
}

std::string sums_lookup(const std::string& sums, const std::string& file)
{
    size_t p = 0;
    while (p < sums.size()) {
        size_t e = sums.find('\n', p);
        if (e == std::string::npos)
            e = sums.size();
        std::string line = sums.substr(p, e - p);
        while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
            line.pop_back();
        size_t sp = line.find(' ');
        if (sp == 64) {
            std::string name = line.substr(sp);
            size_t k = name.find_first_not_of(" *");
            if (k != std::string::npos && name.substr(k) == file)
                return line.substr(0, 64);
        }
        p = e + 1;
    }
    return {};
}

// code_sha256 (the definition is in sdk/include/sc_crypto.hpp and tools/exe_info.py): ImageBase,
// AddressOfEntryPoint, then every section but .rsrc (name, address, size, raw bytes).
// data: data_sha256 instead (no entry point, no .text and no .bind: a packed exe, Steam's DRM)
// BUG-1766: subtraction-based bounds checks live in sc::pe_code_sha256.
std::string pe_code_sha(const std::vector<uint8_t>& d, bool data)
{
    return sc::pe_code_sha256(d.data(), d.size(), data);
}

} // namespace upd
