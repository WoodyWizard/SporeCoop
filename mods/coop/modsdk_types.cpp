// Pure C++20 Modding SDK core engine implementation (modsdk_types.h).
#include "modsdk_types.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <queue>
#include <set>
#include <tuple>
#include <unordered_map>

namespace modsdk {

namespace {

std::string ascii_lower(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (unsigned char c : s)
        out.push_back((c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : (char)c);
    return out;
}

std::string_view trim_ws(std::string_view s)
{
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\n'))
        s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == '\n'))
        s.remove_suffix(1);
    return s;
}

bool has_path_traversal(std::string_view path)
{
    if (path.empty())
        return false;
    if (path.front() == '/' || path.front() == '\\' || path.back() == '/' || path.back() == '\\')
        return true;
    if (path.find(':') != std::string_view::npos)
        return true;
    size_t i = 0;
    while (i < path.size()) {
        size_t j = path.find_first_of("/\\", i);
        if (j == std::string_view::npos)
            j = path.size();
        std::string_view seg = path.substr(i, j - i);
        if (seg.empty() || seg == "." || seg == "..")
            return true;
        i = j + 1;
    }
    return false;
}

std::string_view path_basename(std::string_view p)
{
    while (!p.empty() && (p.back() == '/' || p.back() == '\\'))
        p.remove_suffix(1);
    size_t pos = p.find_last_of("/\\");
    return pos == std::string_view::npos ? p : p.substr(pos + 1);
}

bool ends_with_ci(std::string_view s, std::string_view suffix)
{
    if (s.size() < suffix.size())
        return false;
    std::string_view tail = s.substr(s.size() - suffix.size());
    for (size_t i = 0; i < suffix.size(); i++) {
        unsigned char a = (unsigned char)tail[i];
        unsigned char b = (unsigned char)suffix[i];
        if (a >= 'A' && a <= 'Z')
            a = (unsigned char)(a - 'A' + 'a');
        if (b >= 'A' && b <= 'Z')
            b = (unsigned char)(b - 'A' + 'a');
        if (a != b)
            return false;
    }
    return true;
}

bool parse_int32_sv(std::string_view s, int32_t& out)
{
    if (s.empty())
        return false;
    int32_t v = 0;
    auto r = std::from_chars(s.data(), s.data() + s.size(), v, 10);
    if (r.ec != std::errc{} || r.ptr != s.data() + s.size())
        return false;
    out = v;
    return true;
}

void fnv1a_64_u32(uint64_t& h, uint32_t v)
{
    uint8_t b[4] = {(uint8_t)(v & 0xFFu), (uint8_t)((v >> 8) & 0xFFu), (uint8_t)((v >> 16) & 0xFFu),
                    (uint8_t)((v >> 24) & 0xFFu)};
    h = fnv1a_64(b, 4, h);
}

void fnv1a_64_u64(uint64_t& h, uint64_t v)
{
    fnv1a_64_u32(h, (uint32_t)(v & 0xFFFFFFFFull));
    fnv1a_64_u32(h, (uint32_t)(v >> 32));
}

void fnv1a_64_bytes(uint64_t& h, const uint8_t* p, size_t n)
{
    fnv1a_64_u64(h, (uint64_t)n);
    if (n)
        h = fnv1a_64(p, n, h);
}

void fnv1a_64_lenstr(uint64_t& h, std::string_view s)
{
    fnv1a_64_u32(h, (uint32_t)s.size());
    if (!s.empty())
        h = fnv1a_64(reinterpret_cast<const uint8_t*>(s.data()), s.size(), h);
}

// ---------------------------------------------------------------- Minimal Zero-Dependency JSON Parser

struct JsonVal {
    enum class Type : uint8_t { Null, Bool, Int, Double, String, Array, Object };
    Type type = Type::Null;
    bool bval = false;
    int64_t ival = 0;
    double dval = 0.0;
    std::string sval;
    std::vector<JsonVal> arr;
    std::vector<std::string> obj_keys;
    std::vector<JsonVal> obj_vals;

    const JsonVal* find(std::string_view key) const
    {
        if (type != Type::Object)
            return nullptr;
        for (size_t i = 0; i < obj_keys.size(); i++)
            if (obj_keys[i] == key)
                return &obj_vals[i];
        return nullptr;
    }
};

class JsonParser {
public:
    static constexpr int kMaxDepth = 32;
    static constexpr size_t kMaxInputBytes = 1u << 20;

    explicit JsonParser(std::string_view src) : src_(src)
    {
        if (src_.size() >= 3 && (unsigned char)src_[0] == 0xEF && (unsigned char)src_[1] == 0xBB &&
            (unsigned char)src_[2] == 0xBF)
            pos_ = 3;
    }

    bool parse(JsonVal& out, std::string& err)
    {
        if (src_.size() > kMaxInputBytes) {
            err = "mod.json exceeds 1 MiB limit";
            return false;
        }
        skip_ws();
        if (!parse_value(out, 0, err))
            return false;
        skip_ws();
        if (pos_ != src_.size()) {
            err = "unexpected trailing data in JSON";
            return false;
        }
        return true;
    }

private:
    std::string_view src_;
    size_t pos_ = 0;

    void skip_ws()
    {
        while (pos_ < src_.size()) {
            char c = src_[pos_];
            if (c == ' ' || c == '\t' || c == '\r' || c == '\n')
                pos_++;
            else
                break;
        }
    }

    bool eof() const { return pos_ >= src_.size(); }
    char peek() const { return eof() ? '\0' : src_[pos_]; }

    static void append_utf8(std::string& out, uint32_t cp)
    {
        if (cp <= 0x7Fu) {
            out.push_back((char)cp);
        } else if (cp <= 0x7FFu) {
            out.push_back((char)(0xC0u | (cp >> 6)));
            out.push_back((char)(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0xFFFFu) {
            out.push_back((char)(0xE0u | (cp >> 12)));
            out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back((char)(0x80u | (cp & 0x3Fu)));
        } else if (cp <= 0x10FFFFu) {
            out.push_back((char)(0xF0u | (cp >> 18)));
            out.push_back((char)(0x80u | ((cp >> 12) & 0x3Fu)));
            out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
            out.push_back((char)(0x80u | (cp & 0x3Fu)));
        }
    }

    bool parse_hex4(uint32_t& out)
    {
        if (pos_ + 4 > src_.size())
            return false;
        uint32_t v = 0;
        for (int i = 0; i < 4; i++) {
            char c = src_[pos_ + i];
            uint32_t d = 0;
            if (c >= '0' && c <= '9')
                d = (uint32_t)(c - '0');
            else if (c >= 'a' && c <= 'f')
                d = (uint32_t)(c - 'a' + 10);
            else if (c >= 'A' && c <= 'F')
                d = (uint32_t)(c - 'A' + 10);
            else
                return false;
            v = (v << 4) | d;
        }
        pos_ += 4;
        out = v;
        return true;
    }

    bool parse_string(std::string& out, std::string& err)
    {
        if (eof() || src_[pos_] != '"') {
            err = "expected '\"' starting string";
            return false;
        }
        pos_++;
        out.clear();
        while (!eof()) {
            unsigned char c = (unsigned char)src_[pos_++];
            if (c == '"')
                return true;
            if (c < 0x20u) {
                err = "unescaped control character in JSON string";
                return false;
            }
            if (c != '\\') {
                out.push_back((char)c);
                continue;
            }
            if (eof()) {
                err = "unterminated escape sequence in JSON string";
                return false;
            }
            char esc = src_[pos_++];
            switch (esc) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t u1 = 0;
                if (!parse_hex4(u1)) {
                    err = "invalid \\uXXXX escape in JSON string";
                    return false;
                }
                if (u1 >= 0xD800u && u1 <= 0xDBFFu) {
                    if (pos_ + 2 > src_.size() || src_[pos_] != '\\' || src_[pos_ + 1] != 'u') {
                        err = "missing low surrogate after high surrogate in JSON string";
                        return false;
                    }
                    pos_ += 2;
                    uint32_t u2 = 0;
                    if (!parse_hex4(u2) || u2 < 0xDC00u || u2 > 0xDFFFu) {
                        err = "invalid low surrogate in JSON string";
                        return false;
                    }
                    uint32_t cp = 0x10000u + (((u1 - 0xD800u) << 10) | (u2 - 0xDC00u));
                    append_utf8(out, cp);
                } else if (u1 >= 0xDC00u && u1 <= 0xDFFFu) {
                    err = "unexpected lone low surrogate in JSON string";
                    return false;
                } else {
                    append_utf8(out, u1);
                }
                break;
            }
            default:
                err = "unknown escape sequence in JSON string";
                return false;
            }
        }
        err = "unterminated JSON string";
        return false;
    }

    bool parse_number(JsonVal& out, std::string& err)
    {
        size_t start = pos_;
        if (!eof() && src_[pos_] == '-')
            pos_++;
        if (eof()) {
            err = "incomplete JSON number";
            return false;
        }
        if (src_[pos_] == '0') {
            pos_++;
        } else if (src_[pos_] >= '1' && src_[pos_] <= '9') {
            while (!eof() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        } else {
            err = "invalid JSON number";
            return false;
        }
        bool is_float = false;
        if (!eof() && src_[pos_] == '.') {
            is_float = true;
            pos_++;
            if (eof() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "invalid fractional JSON number";
                return false;
            }
            while (!eof() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        }
        if (!eof() && (src_[pos_] == 'e' || src_[pos_] == 'E')) {
            is_float = true;
            pos_++;
            if (!eof() && (src_[pos_] == '+' || src_[pos_] == '-'))
                pos_++;
            if (eof() || src_[pos_] < '0' || src_[pos_] > '9') {
                err = "invalid exponent in JSON number";
                return false;
            }
            while (!eof() && src_[pos_] >= '0' && src_[pos_] <= '9')
                pos_++;
        }
        std::string_view tok = src_.substr(start, pos_ - start);
        if (!is_float) {
            int64_t iv = 0;
            auto r = std::from_chars(tok.data(), tok.data() + tok.size(), iv, 10);
            if (r.ec == std::errc{} && r.ptr == tok.data() + tok.size()) {
                out.type = JsonVal::Type::Int;
                out.ival = iv;
                out.dval = (double)iv;
                return true;
            }
        }
        std::string tmp(tok);
        char* endp = nullptr;
        double dv = std::strtod(tmp.c_str(), &endp);
        if (!endp || *endp != '\0' || !std::isfinite(dv)) {
            err = "JSON number out of range";
            return false;
        }
        out.type = JsonVal::Type::Double;
        out.dval = dv;
        return true;
    }

    bool parse_value(JsonVal& out, int depth, std::string& err)
    {
        if (depth > kMaxDepth) {
            err = "JSON nesting depth exceeded";
            return false;
        }
        skip_ws();
        if (eof()) {
            err = "unexpected end of JSON input";
            return false;
        }
        char c = peek();
        if (c == '{')
            return parse_object(out, depth + 1, err);
        if (c == '[')
            return parse_array(out, depth + 1, err);
        if (c == '"') {
            out.type = JsonVal::Type::String;
            return parse_string(out.sval, err);
        }
        if (c == '-' || (c >= '0' && c <= '9'))
            return parse_number(out, err);
        if (src_.substr(pos_).starts_with("true")) {
            pos_ += 4;
            out.type = JsonVal::Type::Bool;
            out.bval = true;
            return true;
        }
        if (src_.substr(pos_).starts_with("false")) {
            pos_ += 5;
            out.type = JsonVal::Type::Bool;
            out.bval = false;
            return true;
        }
        if (src_.substr(pos_).starts_with("null")) {
            pos_ += 4;
            out.type = JsonVal::Type::Null;
            return true;
        }
        err = "unexpected token in JSON";
        return false;
    }

    bool parse_array(JsonVal& out, int depth, std::string& err)
    {
        pos_++; // '['
        out.type = JsonVal::Type::Array;
        out.arr.clear();
        skip_ws();
        if (!eof() && peek() == ']') {
            pos_++;
            return true;
        }
        while (true) {
            JsonVal elem;
            if (!parse_value(elem, depth, err))
                return false;
            out.arr.push_back(std::move(elem));
            skip_ws();
            if (eof()) {
                err = "unterminated JSON array";
                return false;
            }
            if (peek() == ']') {
                pos_++;
                return true;
            }
            if (peek() != ',') {
                err = "expected ',' or ']' in JSON array";
                return false;
            }
            pos_++;
        }
    }

    bool parse_object(JsonVal& out, int depth, std::string& err)
    {
        pos_++; // '{'
        out.type = JsonVal::Type::Object;
        out.obj_keys.clear();
        out.obj_vals.clear();
        skip_ws();
        if (!eof() && peek() == '}') {
            pos_++;
            return true;
        }
        while (true) {
            skip_ws();
            std::string key;
            if (!parse_string(key, err))
                return false;
            skip_ws();
            if (eof() || peek() != ':') {
                err = "expected ':' after JSON object key";
                return false;
            }
            pos_++;
            JsonVal val;
            if (!parse_value(val, depth, err))
                return false;
            out.obj_keys.push_back(std::move(key));
            out.obj_vals.push_back(std::move(val));
            skip_ws();
            if (eof()) {
                err = "unterminated JSON object";
                return false;
            }
            if (peek() == '}') {
                pos_++;
                return true;
            }
            if (peek() != ',') {
                err = "expected ',' or '}' in JSON object";
                return false;
            }
            pos_++;
        }
    }
};

// ---------------------------------------------------------------- Lightweight XML Helpers (for ModInfo.xml)

std::string decode_xml_entities(std::string_view s)
{
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size();) {
        if (s[i] != '&') {
            out.push_back(s[i++]);
            continue;
        }
        size_t semi = s.find(';', i + 1);
        if (semi == std::string_view::npos || semi - i > 12) {
            out.push_back(s[i++]);
            continue;
        }
        std::string_view ent = s.substr(i + 1, semi - i - 1);
        if (ent == "amp") {
            out.push_back('&');
        } else if (ent == "lt") {
            out.push_back('<');
        } else if (ent == "gt") {
            out.push_back('>');
        } else if (ent == "quot") {
            out.push_back('"');
        } else if (ent == "apos") {
            out.push_back('\'');
        } else if (!ent.empty() && ent[0] == '#') {
            uint32_t cp = 0;
            bool ok = false;
            if (ent.size() > 2 && (ent[1] == 'x' || ent[1] == 'X')) {
                auto sub = ent.substr(2);
                auto r = std::from_chars(sub.data(), sub.data() + sub.size(), cp, 16);
                ok = r.ec == std::errc{} && r.ptr == sub.data() + sub.size();
            } else if (ent.size() > 1) {
                auto sub = ent.substr(1);
                auto r = std::from_chars(sub.data(), sub.data() + sub.size(), cp, 10);
                ok = r.ec == std::errc{} && r.ptr == sub.data() + sub.size();
            }
            if (ok && cp > 0 && cp <= 0x10FFFFu) {
                if (cp <= 0x7Fu) {
                    out.push_back((char)cp);
                } else if (cp <= 0x7FFu) {
                    out.push_back((char)(0xC0u | (cp >> 6)));
                    out.push_back((char)(0x80u | (cp & 0x3Fu)));
                } else if (cp <= 0xFFFFu) {
                    out.push_back((char)(0xE0u | (cp >> 12)));
                    out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
                    out.push_back((char)(0x80u | (cp & 0x3Fu)));
                } else {
                    out.push_back((char)(0xF0u | (cp >> 18)));
                    out.push_back((char)(0x80u | ((cp >> 12) & 0x3Fu)));
                    out.push_back((char)(0x80u | ((cp >> 6) & 0x3Fu)));
                    out.push_back((char)(0x80u | (cp & 0x3Fu)));
                }
            } else {
                out.append(s.substr(i, semi - i + 1));
            }
        } else {
            out.append(s.substr(i, semi - i + 1));
        }
        i = semi + 1;
    }
    return out;
}

bool parse_xml_attrs(std::string_view attr_text, std::map<std::string, std::string>& attrs, std::string& err)
{
    attrs.clear();
    size_t i = 0;
    const size_t n = attr_text.size();
    while (i < n) {
        while (i < n && std::isspace((unsigned char)attr_text[i]))
            i++;
        if (i >= n)
            break;
        size_t ks = i;
        while (i < n && !std::isspace((unsigned char)attr_text[i]) && attr_text[i] != '=')
            i++;
        std::string key(attr_text.substr(ks, i - ks));
        while (i < n && std::isspace((unsigned char)attr_text[i]))
            i++;
        if (i >= n || attr_text[i] != '=') {
            err = "malformed XML attribute in ModInfo.xml";
            return false;
        }
        i++;
        while (i < n && std::isspace((unsigned char)attr_text[i]))
            i++;
        if (i >= n || (attr_text[i] != '"' && attr_text[i] != '\'')) {
            err = "missing quoted XML attribute value in ModInfo.xml";
            return false;
        }
        char q = attr_text[i++];
        size_t vs = i;
        while (i < n && attr_text[i] != q)
            i++;
        if (i >= n) {
            err = "unterminated XML attribute quote in ModInfo.xml";
            return false;
        }
        attrs[ascii_lower(key)] = decode_xml_entities(attr_text.substr(vs, i - vs));
        i++;
    }
    return true;
}

void split_sporemod_files(std::string_view text, std::vector<std::string>& out)
{
    // SporeModAPI Easy Installer separates multi-file entries with '?' (or commas/newlines).
    size_t i = 0;
    while (i < text.size()) {
        size_t j = text.find_first_of("?,\r\n", i);
        if (j == std::string_view::npos)
            j = text.size();
        std::string_view tok = trim_ws(text.substr(i, j - i));
        if (!tok.empty()) {
            std::string dec = decode_xml_entities(tok);
            if (std::find(out.begin(), out.end(), dec) == out.end())
                out.push_back(std::move(dec));
        }
        i = j + 1;
    }
}

void append_unique(std::vector<std::string>& vec, const std::string& val)
{
    if (!val.empty() && std::find(vec.begin(), vec.end(), val) == vec.end())
        vec.push_back(val);
}

bool read_string_array(const JsonVal& arr_val, std::vector<std::string>& out, bool forbid_traversal, std::string& err,
                       const char* field_name)
{
    if (arr_val.type != JsonVal::Type::Array) {
        err = std::string("'") + field_name + "' must be an array of strings";
        return false;
    }
    out.clear();
    for (const auto& elem : arr_val.arr) {
        if (elem.type != JsonVal::Type::String || elem.sval.empty()) {
            err = std::string("'") + field_name + "' elements must be non-empty strings";
            return false;
        }
        if (forbid_traversal && has_path_traversal(elem.sval)) {
            err = std::string("'") + field_name + "' contains unsafe path: " + elem.sval;
            return false;
        }
        out.push_back(elem.sval);
    }
    return true;
}

} // namespace

// ---------------------------------------------------------------- Enum Helpers

const char* mod_kind_name(ModKind k)
{
    switch (k) {
    case ModKind::Unknown: return "unknown";
    case ModKind::SdkDll: return "sdk_dll";
    case ModKind::ModApiBridge: return "modapi_bridge";
    case ModKind::Package: return "package";
    case ModKind::Hybrid: return "hybrid";
    case ModKind::ExternalLoader: return "external_loader";
    }
    return "unknown";
}

bool parse_mod_kind(std::string_view s, ModKind& out)
{
    std::string l = ascii_lower(trim_ws(s));
    if (l == "sdk_dll" || l == "sdk" || l == "dll") {
        out = ModKind::SdkDll;
        return true;
    }
    if (l == "modapi_bridge" || l == "modapi") {
        out = ModKind::ModApiBridge;
        return true;
    }
    if (l == "package" || l == "pkg" || l == "dbpf") {
        out = ModKind::Package;
        return true;
    }
    if (l == "hybrid" || l == "sporemod") {
        out = ModKind::Hybrid;
        return true;
    }
    if (l == "external_loader" || l == "external" || l == "loader") {
        out = ModKind::ExternalLoader;
        return true;
    }
    if (l == "unknown") {
        out = ModKind::Unknown;
        return true;
    }
    return false;
}

const char* mod_tier_name(ModTier t)
{
    switch (t) {
    case ModTier::ClientOnly: return "client_only";
    case ModTier::AssetCompat: return "asset_compat";
    case ModTier::GameplaySync: return "gameplay_sync";
    }
    return "client_only";
}

bool parse_mod_tier(std::string_view s, ModTier& out)
{
    std::string l = ascii_lower(trim_ws(s));
    if (l == "client_only" || l == "client" || l == "cosmetic") {
        out = ModTier::ClientOnly;
        return true;
    }
    if (l == "asset_compat" || l == "asset" || l == "parts" || l == "optional") {
        out = ModTier::AssetCompat;
        return true;
    }
    if (l == "gameplay_sync" || l == "gameplay" || l == "synced" || l == "required") {
        out = ModTier::GameplaySync;
        return true;
    }
    return false;
}

const char* mismatch_policy_name(MismatchPolicy p)
{
    switch (p) {
    case MismatchPolicy::Warn: return "warn";
    case MismatchPolicy::Strict: return "strict";
    case MismatchPolicy::Allow: return "allow";
    }
    return "warn";
}

bool parse_mismatch_policy(std::string_view s, MismatchPolicy& out)
{
    std::string l = ascii_lower(trim_ws(s));
    if (l == "warn") {
        out = MismatchPolicy::Warn;
        return true;
    }
    if (l == "strict") {
        out = MismatchPolicy::Strict;
        return true;
    }
    if (l == "allow" || l == "permissive") {
        out = MismatchPolicy::Allow;
        return true;
    }
    return false;
}

// ---------------------------------------------------------------- Hashing, Validation & SemVer

uint32_t mod_id_hash_sv(std::string_view id)
{
    uint32_t h = 0x811C9DC5u;
    for (unsigned char c : id) {
        h ^= c;
        h *= 0x01000193u;
    }
    return h;
}

uint32_t mod_id_hash(const std::string& id) { return mod_id_hash_sv(id); }

uint64_t fnv1a_64(const uint8_t* data, size_t len, uint64_t seed)
{
    uint64_t h = seed;
    for (size_t i = 0; i < len; i++) {
        h ^= data[i];
        h *= 0x100000001B3ull;
    }
    return h;
}

uint64_t fnv1a_64_str(std::string_view s, uint64_t seed)
{
    return fnv1a_64(reinterpret_cast<const uint8_t*>(s.data()), s.size(), seed);
}

uint64_t content_hash64(const uint8_t* data, size_t len)
{
    // Dual-lane FNV-1a 64-bit + Sip-style ARX accumulation + SplitMix64 avalanche finalizer.
    uint64_t h1 = 0xCBF29CE484222325ull;
    uint64_t h2 = 0x736F6D6570736575ull ^ (uint64_t)len;
    if (data && len > 0) {
        for (size_t i = 0; i < len; i++) {
            uint64_t b = data[i];
            h1 ^= b;
            h1 *= 0x100000001B3ull;
            h2 += b + 0x9E3779B97F4A7C15ull;
            h2 = (h2 << 13) | (h2 >> 51);
            h2 ^= h1;
        }
    }
    uint64_t v = h1 ^ ((h2 << 17) | (h2 >> 47)) ^ ((uint64_t)len * 0x9E3779B97F4A7C15ull);
    v ^= v >> 30;
    v *= 0xBF58476D1CE4E5B9ull;
    v ^= v >> 27;
    v *= 0x94D049BB133111EBull;
    v ^= v >> 31;
    return v == 0 ? 1ull : v;
}

uint64_t content_hash64(const std::vector<uint8_t>& data)
{
    return content_hash64(data.empty() ? nullptr : data.data(), data.size());
}

static bool is_windows_reserved_name(std::string_view s)
{
    if (s.empty())
        return false;
    if (s.back() == '.' || s.back() == ' ')
        return true;
    const size_t dot = s.find('.');
    const std::string stem = ascii_lower(dot == std::string_view::npos ? s : s.substr(0, dot));
    if (stem == "con" || stem == "prn" || stem == "aux" || stem == "nul")
        return true;
    if (stem.size() == 4 && (stem.rfind("com", 0) == 0 || stem.rfind("lpt", 0) == 0) &&
        stem[3] >= '1' && stem[3] <= '9')
        return true;
    return false;
}

bool is_safe_world_file_key(const std::string& key)
{
    // Strict ^[a-zA-Z0-9._-]{1,64}$ plus rejection of ".", any ".." substring, trailing '.'/' ',
    // and Windows reserved device names (CON, PRN, AUX, NUL, COM1..9, LPT1..9, with or without .ext).
    // Automatically rejects '/', '\', ':', drive prefixes, whitespace, and control bytes.
    if (key.empty() || key.size() > 64 || key == ".")
        return false;
    for (size_t i = 0; i < key.size(); i++) {
        char c = key[i];
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' || c == '_' ||
                  c == '-';
        if (!ok)
            return false;
        if (c == '.' && i + 1 < key.size() && key[i + 1] == '.')
            return false;
    }
    return !is_windows_reserved_name(key);
}

bool is_valid_mod_id(std::string_view id)
{
    // Matches ^[a-z0-9][a-z0-9._-]{1,35}$ (total 2..36 chars so "mod." + id <= 40 chars).
    // Rejects "..", reserved "sporecoop.*" namespace (except official bundled "sporecoop.compathub"),
    // trailing '.'/' ', and Windows reserved device names.
    if (id.size() < 2 || id.size() > 36)
        return false;
    if (id == "sporecoop" || (id.rfind("sporecoop.", 0) == 0 && id != "sporecoop.compathub"))
        return false; // Reserved internal namespace (sporecoop.diag, sporecoop.limits, ...)
    auto is_alnum_lower = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!is_alnum_lower(id.front()))
        return false;
    for (size_t i = 0; i < id.size(); i++) {
        char c = id[i];
        if (!is_alnum_lower(c) && c != '.' && c != '_' && c != '-')
            return false;
        if (c == '.' && i + 1 < id.size() && id[i + 1] == '.')
            return false;
    }
    return !is_windows_reserved_name(id);
}

bool is_claim_query(std::string_view query)
{
    constexpr std::string_view kPrefix = "@claim:";
    return query.size() >= kPrefix.size() && query.substr(0, kPrefix.size()) == kPrefix;
}

bool parse_claim_query(std::string_view query, std::string& out_claim_lower)
{
    out_claim_lower.clear();
    if (!is_claim_query(query))
        return false;
    constexpr size_t kPrefixLen = 7u;
    constexpr size_t kMaxClaimLen = 128u;
    std::string_view tail = query.substr(kPrefixLen);
    if (tail.empty() || tail.size() > kMaxClaimLen)
        return false;
    out_claim_lower.reserve(tail.size());
    for (unsigned char c : tail) {
        if (c < 0x21u || c > 0x7Eu)
            return false;
        out_claim_lower.push_back((c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c));
    }
    return true;
}

bool claim_equals_ci(std::string_view a, std::string_view b)
{
    std::string_view ta = trim_ws(a);
    std::string_view tb = trim_ws(b);
    if (ta.size() != tb.size())
        return false;
    for (size_t i = 0; i < ta.size(); ++i) {
        unsigned char ca = static_cast<unsigned char>(ta[i]);
        unsigned char cb = static_cast<unsigned char>(tb[i]);
        if (ca >= 'A' && ca <= 'Z')
            ca = static_cast<unsigned char>(ca - 'A' + 'a');
        if (cb >= 'A' && cb <= 'Z')
            cb = static_cast<unsigned char>(cb - 'A' + 'a');
        if (ca != cb)
            return false;
    }
    return true;
}

bool is_valid_option_key(std::string_view key)
{
    // Matches ^[a-z0-9][a-z0-9._-]{0,47}$ (forbids "kv:" wire prefix and special chars).
    if (key.empty() || key.size() > 48)
        return false;
    if (key.rfind("kv:", 0) == 0)
        return false;
    auto is_alnum_lower = [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'); };
    if (!is_alnum_lower(key.front()))
        return false;
    for (char c : key) {
        if (!is_alnum_lower(c) && c != '.' && c != '_' && c != '-')
            return false;
    }
    return true;
}

bool is_valid_ini_token(std::string_view token)
{
    if (token.empty() || token.size() > 64)
        return false;
    for (char c : token) {
        bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '.' ||
                  c == '_' || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

bool is_valid_store_feature(std::string_view feature)
{
    if (feature.empty() || feature.size() > 40)
        return false;
    for (char c : feature) {
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
            return false;
    }
    return true;
}

std::string store_feature_name(std::string_view id)
{
    std::string body;
    body.reserve(std::min<size_t>(id.size(), 36));
    bool prev_dot = false;
    for (unsigned char uc : id) {
        char c = (uc >= 'A' && uc <= 'Z') ? (char)(uc - 'A' + 'a') : (char)uc;
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok)
            c = '_';
        if (c == '.' && (body.empty() || prev_dot))
            continue;
        prev_dot = (c == '.');
        body.push_back(c);
        if (body.size() >= 36)
            break;
    }
    while (!body.empty() && body.back() == '.')
        body.pop_back();
    bool has_alnum = false;
    for (char c : body)
        if ((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            has_alnum = true;
    if (!has_alnum)
        return "";
    std::string out = "mod." + body;
    return is_valid_store_feature(out) ? out : "";
}

SemVer parse_semver(std::string_view s)
{
    SemVer v;
    s = trim_ws(s);
    if (s.empty())
        return v;
    if (s.front() == 'v' || s.front() == 'V')
        s.remove_prefix(1);
    if (s.empty())
        return v;
    // Strip build metadata "+..."
    size_t plus = s.find('+');
    if (plus != std::string_view::npos)
        s = s.substr(0, plus);
    // Split prerelease "-..."
    size_t dash = s.find('-');
    if (dash != std::string_view::npos) {
        v.prerelease = std::string(s.substr(dash + 1));
        s = s.substr(0, dash);
    }
    if (s.empty())
        return v;
    int parts[4] = {0, 0, 0, 0};
    int count = 0;
    size_t i = 0;
    while (i <= s.size()) {
        if (count >= 4)
            return SemVer{};
        size_t dot = s.find('.', i);
        std::string_view tok = (dot == std::string_view::npos) ? s.substr(i) : s.substr(i, dot - i);
        if (tok.empty())
            return SemVer{};
        for (char c : tok)
            if (c < '0' || c > '9')
                return SemVer{};
        int32_t num = 0;
        if (!parse_int32_sv(tok, num) || num < 0)
            return SemVer{};
        parts[count++] = num;
        if (dot == std::string_view::npos)
            break;
        i = dot + 1;
    }
    if (count < 1)
        return SemVer{};
    v.major = parts[0];
    v.minor = parts[1];
    v.patch = parts[2];
    v.hotfix = parts[3];
    v.valid = true;
    return v;
}

bool is_valid_mod_version(std::string_view s)
{
    if (s.empty() || s.size() > kMaxModVersionLen)
        return false;
    return parse_semver(s).valid;
}

static bool is_ascii_digits(std::string_view s)
{
    if (s.empty())
        return false;
    for (char c : s) {
        if (c < '0' || c > '9')
            return false;
    }
    return true;
}

static int compare_numeric_sv(std::string_view a, std::string_view b)
{
    while (a.size() > 1 && a.front() == '0')
        a.remove_prefix(1);
    while (b.size() > 1 && b.front() == '0')
        b.remove_prefix(1);
    if (a.size() != b.size())
        return a.size() < b.size() ? -1 : 1;
    int cmp = a.compare(b);
    return cmp < 0 ? -1 : (cmp > 0 ? 1 : 0);
}

static int compare_semver_prerelease(std::string_view a, std::string_view b)
{
    size_t pa = 0;
    size_t pb = 0;
    while (pa <= a.size() && pb <= b.size()) {
        const size_t da = a.find('.', pa);
        const size_t db = b.find('.', pb);
        const std::string_view ta = (da == std::string_view::npos) ? a.substr(pa) : a.substr(pa, da - pa);
        const std::string_view tb = (db == std::string_view::npos) ? b.substr(pb) : b.substr(pb, db - pb);

        const bool na = is_ascii_digits(ta);
        const bool nb = is_ascii_digits(tb);
        if (na && nb) {
            int cmp = compare_numeric_sv(ta, tb);
            if (cmp != 0)
                return cmp;
        } else if (na != nb) {
            // SemVer 2.0.0 section 11.4.3: numeric identifiers always have lower precedence than non-numeric.
            return na ? -1 : 1;
        } else if (ta != tb) {
            return ta < tb ? -1 : 1;
        }

        const bool end_a = (da == std::string_view::npos);
        const bool end_b = (db == std::string_view::npos);
        if (end_a || end_b) {
            if (end_a && end_b)
                return 0;
            // SemVer 2.0.0 section 11.4.4: a larger set of prerelease fields has higher precedence.
            return end_a ? -1 : 1;
        }
        pa = da + 1;
        pb = db + 1;
    }
    return 0;
}

int compare_semver(const SemVer& a, const SemVer& b)
{
    if (a.major != b.major)
        return a.major < b.major ? -1 : 1;
    if (a.minor != b.minor)
        return a.minor < b.minor ? -1 : 1;
    if (a.patch != b.patch)
        return a.patch < b.patch ? -1 : 1;
    if (a.hotfix != b.hotfix)
        return a.hotfix < b.hotfix ? -1 : 1;
    // Release (empty prerelease) is newer than any prerelease of same major.minor.patch.hotfix.
    if (a.prerelease.empty() != b.prerelease.empty())
        return a.prerelease.empty() ? 1 : -1;
    if (a.prerelease.empty())
        return 0;
    return compare_semver_prerelease(a.prerelease, b.prerelease);
}

bool version_satisfies(std::string_view actual, std::string_view min_required)
{
    min_required = trim_ws(min_required);
    if (min_required.empty())
        return true;
    SemVer a = parse_semver(actual);
    SemVer m = parse_semver(min_required);
    if (!a.valid || !m.valid)
        return false;
    return compare_semver(a, m) >= 0;
}

// ---------------------------------------------------------------- mod.json Parser

bool parse_mod_json(std::string_view json_text, ModManifest& out, std::string* err)
{
    out = ModManifest{};
    std::string local_err;
    auto fail = [&](const std::string& msg) {
        out = ModManifest{};
        if (err)
            *err = msg;
        return false;
    };

    JsonVal root;
    JsonParser parser(json_text);
    if (!parser.parse(root, local_err))
        return fail(local_err);
    if (root.type != JsonVal::Type::Object)
        return fail("mod.json root must be a JSON object");

    auto req_str = [&](const char* k, std::string& dst) -> bool {
        const JsonVal* v = root.find(k);
        if (!v || v->type != JsonVal::Type::String || v->sval.empty()) {
            local_err = std::string("missing or invalid required string field '") + k + "'";
            return false;
        }
        dst = v->sval;
        return true;
    };

    if (!req_str("id", out.id))
        return fail(local_err);
    if (!is_valid_mod_id(out.id))
        return fail("invalid mod id '" + out.id + "' (must match ^[a-z0-9][a-z0-9._-]{1,35}$)");
    if (!req_str("name", out.name))
        return fail(local_err);
    if (!req_str("version", out.version))
        return fail(local_err);
    if (out.version.size() > kMaxModVersionLen)
        return fail("version '" + out.version + "' exceeds maximum length of 31 bytes");
    if (!parse_semver(out.version).valid)
        return fail("invalid semver version '" + out.version + "'");

    if (const JsonVal* v = root.find("author")) {
        if (v->type != JsonVal::Type::String)
            return fail("'author' must be a string");
        out.author = v->sval;
    } else if (const JsonVal* va = root.find("authors")) {
        std::vector<std::string> authors;
        if (!read_string_array(*va, authors, false, local_err, "authors"))
            return fail(local_err);
        for (size_t i = 0; i < authors.size(); i++)
            out.author += (i ? ", " : "") + authors[i];
    }

    if (const JsonVal* v = root.find("description")) {
        if (v->type != JsonVal::Type::String)
            return fail("'description' must be a string");
        out.description = v->sval;
    }

    if (const JsonVal* v = root.find("entry")) {
        if (v->type != JsonVal::Type::String)
            return fail("'entry' must be a string");
        if (!v->sval.empty()) {
            if (has_path_traversal(v->sval))
                return fail("'entry' contains unsafe path traversal");
            if (!ends_with_ci(v->sval, ".dll"))
                return fail("'entry' must end with '.dll'");
        }
        out.entry = v->sval;
    }

    if (const JsonVal* v = root.find("packages")) {
        if (!read_string_array(*v, out.packages, true, local_err, "packages"))
            return fail(local_err);
        for (const auto& pkg : out.packages) {
            if (!ends_with_ci(pkg, ".package"))
                return fail("packages entry '" + pkg + "' must end with '.package'");
        }
    }

    if (const JsonVal* v = root.find("min_coop_version")) {
        if (v->type != JsonVal::Type::String)
            return fail("'min_coop_version' must be a string");
        if (!v->sval.empty() && !parse_semver(v->sval).valid)
            return fail("invalid 'min_coop_version': " + v->sval);
        out.min_coop_version = v->sval;
    }

    bool kind_set = false;
    if (const JsonVal* v = root.find("kind")) {
        if (v->type == JsonVal::Type::String) {
            if (!parse_mod_kind(v->sval, out.kind))
                return fail("unknown mod kind '" + v->sval + "'");
            kind_set = true;
        } else if (v->type == JsonVal::Type::Int && v->ival >= 0 && v->ival <= 5) {
            out.kind = static_cast<ModKind>(v->ival);
            kind_set = true;
        } else {
            return fail("'kind' must be a valid kind string or integer 0..5");
        }
    }
    if (!kind_set) {
        if (!out.entry.empty() && !out.packages.empty())
            out.kind = ModKind::Hybrid;
        else if (!out.packages.empty())
            out.kind = ModKind::Package;
        else
            out.kind = ModKind::SdkDll;
    }

    bool tier_set = false;
    if (const JsonVal* v = root.find("tier")) {
        if (v->type == JsonVal::Type::String) {
            if (!parse_mod_tier(v->sval, out.tier))
                return fail("unknown mod tier '" + v->sval + "'");
            tier_set = true;
        } else if (v->type == JsonVal::Type::Int && v->ival >= 0 && v->ival <= 2) {
            out.tier = static_cast<ModTier>(v->ival);
            tier_set = true;
        } else {
            return fail("'tier' must be a valid tier string or integer 0..2");
        }
    }
    if (!tier_set) {
        if (out.kind == ModKind::Package)
            out.tier = ModTier::AssetCompat;
        else if (out.kind == ModKind::ExternalLoader)
            out.tier = ModTier::ClientOnly;
        else
            out.tier = ModTier::GameplaySync;
    }

    if (const JsonVal* v = root.find("dependencies")) {
        if (v->type != JsonVal::Type::Array)
            return fail("'dependencies' must be an array");
        for (const auto& elem : v->arr) {
            ModDependency dep;
            if (elem.type == JsonVal::Type::String) {
                dep.id = elem.sval;
            } else if (elem.type == JsonVal::Type::Object) {
                const JsonVal* did = elem.find("id");
                if (!did || did->type != JsonVal::Type::String || did->sval.empty())
                    return fail("dependency entry missing string 'id'");
                dep.id = did->sval;
                if (const JsonVal* mv = elem.find("min_version")) {
                    if (mv->type != JsonVal::Type::String)
                        return fail("dependency 'min_version' must be a string");
                    if (!mv->sval.empty() && !parse_semver(mv->sval).valid)
                        return fail("dependency '" + dep.id + "' has invalid min_version '" + mv->sval + "'");
                    dep.min_version = mv->sval;
                }
                if (const JsonVal* opt = elem.find("optional")) {
                    if (opt->type != JsonVal::Type::Bool)
                        return fail("dependency 'optional' must be a boolean");
                    dep.optional = opt->bval;
                }
            } else {
                return fail("dependency entry must be an object or string");
            }
            if (!is_valid_mod_id(dep.id))
                return fail("dependency has invalid id '" + dep.id + "'");
            out.dependencies.push_back(std::move(dep));
        }
    }

    if (const JsonVal* v = root.find("load_after")) {
        if (!read_string_array(*v, out.load_after, false, local_err, "load_after"))
            return fail(local_err);
    } else if (const JsonVal* vc = root.find("loadAfter")) {
        if (!read_string_array(*vc, out.load_after, false, local_err, "loadAfter"))
            return fail(local_err);
    }

    if (const JsonVal* v = root.find("load_before")) {
        if (!read_string_array(*v, out.load_before, false, local_err, "load_before"))
            return fail(local_err);
    } else if (const JsonVal* vc = root.find("loadBefore")) {
        if (!read_string_array(*vc, out.load_before, false, local_err, "loadBefore"))
            return fail(local_err);
    }

    if (const JsonVal* v = root.find("claims")) {
        if (!read_string_array(*v, out.claims, false, local_err, "claims"))
            return fail(local_err);
    }

    if (const JsonVal* v = root.find("channels")) {
        if (!read_string_array(*v, out.channels, false, local_err, "channels"))
            return fail(local_err);
    }

    if (const JsonVal* v = root.find("options")) {
        if (v->type != JsonVal::Type::Array)
            return fail("'options' must be an array");
        std::set<std::string> seen_keys;
        for (const auto& elem : v->arr) {
            if (elem.type != JsonVal::Type::Object)
                return fail("each entry in 'options' must be an object");
            ModOptionDecl opt;
            const JsonVal* ok = elem.find("key");
            if (!ok || ok->type != JsonVal::Type::String || ok->sval.empty())
                return fail("option missing non-empty string 'key'");
            if (!is_valid_option_key(ok->sval))
                return fail("invalid option key '" + ok->sval + "' (must match ^[a-z0-9][a-z0-9._-]{0,47}$)");
            opt.key = ok->sval;
            if (!seen_keys.insert(opt.key).second)
                return fail("duplicate option key '" + opt.key + "'");
            if (const JsonVal* ol = elem.find("label")) {
                if (ol->type != JsonVal::Type::String)
                    return fail("option 'label' must be a string");
                opt.label = ol->sval;
            } else {
                opt.label = opt.key;
            }
            if (const JsonVal* ot = elem.find("tooltip")) {
                if (ot->type != JsonVal::Type::String)
                    return fail("option 'tooltip' must be a string");
                opt.tooltip = ot->sval;
            }
            if (const JsonVal* okind = elem.find("kind")) {
                if (okind->type == JsonVal::Type::String) {
                    std::string kl = ascii_lower(okind->sval);
                    if (kl == "toggle" || kl == "bool")
                        opt.kind = ModOptionKind::Toggle;
                    else if (kl == "choice" || kl == "enum")
                        opt.kind = ModOptionKind::Choice;
                    else if (kl == "int" || kl == "int_range" || kl == "range" || kl == "integer")
                        opt.kind = ModOptionKind::IntRange;
                    else
                        return fail("unknown option kind '" + okind->sval + "'");
                } else if (okind->type == JsonVal::Type::Int && okind->ival >= 0 && okind->ival <= 2) {
                    opt.kind = static_cast<ModOptionKind>(okind->ival);
                } else {
                    return fail("option 'kind' must be toggle, choice, or int");
                }
            }
            if (const JsonVal* ch = elem.find("choices")) {
                if (!read_string_array(*ch, opt.choices, false, local_err, "choices"))
                    return fail(local_err);
            }
            if (opt.kind == ModOptionKind::Toggle) {
                opt.min_val = 0;
                opt.max_val = 1;
            } else if (opt.kind == ModOptionKind::Choice) {
                if (opt.choices.empty())
                    return fail("choice option '" + opt.key + "' requires non-empty 'choices'");
                opt.min_val = 0;
                opt.max_val = (int32_t)opt.choices.size() - 1;
            }
            if (const JsonVal* mn = elem.find("min_val")) {
                if (mn->type != JsonVal::Type::Int)
                    return fail("option 'min_val' must be an integer");
                opt.min_val = (int32_t)mn->ival;
            }
            if (const JsonVal* mx = elem.find("max_val")) {
                if (mx->type != JsonVal::Type::Int)
                    return fail("option 'max_val' must be an integer");
                opt.max_val = (int32_t)mx->ival;
            }
            if (opt.min_val > opt.max_val)
                return fail("option '" + opt.key + "' has min_val > max_val");

            const JsonVal* dv = elem.find("default_val");
            if (!dv)
                dv = elem.find("default");
            if (dv) {
                if (dv->type == JsonVal::Type::Bool && opt.kind == ModOptionKind::Toggle) {
                    opt.default_val = dv->bval ? 1 : 0;
                } else if (dv->type == JsonVal::Type::Int) {
                    opt.default_val = (int32_t)dv->ival;
                } else if (dv->type == JsonVal::Type::String && opt.kind == ModOptionKind::Choice) {
                    auto it = std::find(opt.choices.begin(), opt.choices.end(), dv->sval);
                    if (it == opt.choices.end())
                        return fail("choice option '" + opt.key + "' default_val not found in choices");
                    opt.default_val = (int32_t)std::distance(opt.choices.begin(), it);
                } else {
                    return fail("option '" + opt.key + "' has invalid 'default_val'");
                }
            } else {
                opt.default_val = opt.min_val;
            }
            if (opt.default_val < opt.min_val || opt.default_val > opt.max_val)
                return fail("option '" + opt.key + "' default_val out of [min_val, max_val]");

            if (const JsonVal* hs = elem.find("host_synced")) {
                if (hs->type != JsonVal::Type::Bool)
                    return fail("option 'host_synced' must be a boolean");
                opt.host_synced = hs->bval;
            }
            out.options.push_back(std::move(opt));
        }
    }

    return true;
}

// ---------------------------------------------------------------- ModInfo.xml Parser

bool parse_modinfo_xml(std::string_view xml_text, SporeModXmlInfo& out, std::string* err)
{
    out = SporeModXmlInfo{};
    auto fail = [&](const std::string& msg) {
        out = SporeModXmlInfo{};
        if (err)
            *err = msg;
        return false;
    };

    if (xml_text.size() >= 3 && (unsigned char)xml_text[0] == 0xEF && (unsigned char)xml_text[1] == 0xBB &&
        (unsigned char)xml_text[2] == 0xBF)
        xml_text.remove_prefix(3);

    bool found_mod_root = false;
    size_t i = 0;
    const size_t n = xml_text.size();

    while (i < n) {
        size_t lt = xml_text.find('<', i);
        if (lt == std::string_view::npos)
            break;
        i = lt;
        if (xml_text.substr(i).starts_with("<!--")) {
            size_t end = xml_text.find("-->", i + 4);
            if (end == std::string_view::npos)
                return fail("unterminated XML comment in ModInfo.xml");
            i = end + 3;
            continue;
        }
        if (xml_text.substr(i).starts_with("<?")) {
            size_t end = xml_text.find("?>", i + 2);
            if (end == std::string_view::npos)
                return fail("unterminated XML processing instruction in ModInfo.xml");
            i = end + 2;
            continue;
        }
        if (xml_text.substr(i).starts_with("<![CDATA[")) {
            size_t end = xml_text.find("]]>", i + 9);
            if (end == std::string_view::npos)
                return fail("unterminated CDATA in ModInfo.xml");
            i = end + 3;
            continue;
        }
        // Find matching '>' outside quotes.
        size_t gt = i + 1;
        char quote = 0;
        while (gt < n) {
            char c = xml_text[gt];
            if (quote) {
                if (c == quote)
                    quote = 0;
            } else if (c == '"' || c == '\'') {
                quote = c;
            } else if (c == '>') {
                break;
            }
            gt++;
        }
        if (gt >= n)
            return fail("unterminated XML tag in ModInfo.xml");

        std::string_view tag_body = trim_ws(xml_text.substr(i + 1, gt - (i + 1)));
        i = gt + 1;
        if (tag_body.empty() || tag_body.front() == '/' || tag_body.front() == '!')
            continue;

        bool self_closing = false;
        if (!tag_body.empty() && tag_body.back() == '/') {
            self_closing = true;
            tag_body.remove_suffix(1);
            tag_body = trim_ws(tag_body);
        }

        size_t sp = 0;
        while (sp < tag_body.size() && !std::isspace((unsigned char)tag_body[sp]))
            sp++;
        std::string tag = ascii_lower(tag_body.substr(0, sp));
        std::string_view attr_part = sp < tag_body.size() ? tag_body.substr(sp) : std::string_view{};

        std::map<std::string, std::string> attrs;
        std::string attr_err;
        if (!parse_xml_attrs(attr_part, attrs, attr_err))
            return fail(attr_err);

        auto read_inner_text = [&](std::string_view close_tag_lower) -> std::string_view {
            if (self_closing)
                return {};
            size_t scan = i;
            while (scan < n) {
                size_t next_lt = xml_text.find('<', scan);
                if (next_lt == std::string_view::npos)
                    break;
                if (next_lt + 2 < n && xml_text[next_lt + 1] == '/') {
                    size_t end_gt = xml_text.find('>', next_lt + 2);
                    if (end_gt == std::string_view::npos)
                        break;
                    std::string cname = ascii_lower(trim_ws(xml_text.substr(next_lt + 2, end_gt - (next_lt + 2))));
                    if (cname == close_tag_lower) {
                        std::string_view inner = xml_text.substr(i, next_lt - i);
                        i = end_gt + 1;
                        return inner;
                    }
                    scan = end_gt + 1;
                } else {
                    break; // nested element; don't consume past inner tag
                }
            }
            return {};
        };

        if (tag == "mod") {
            found_mod_root = true;
            if (auto it = attrs.find("displayname"); it != attrs.end())
                out.display_name = it->second;
            if (auto it = attrs.find("unique"); it != attrs.end())
                out.unique_id = it->second;
            if (auto it = attrs.find("version"); it != attrs.end())
                out.version = it->second;
            if (auto it = attrs.find("dllsbuild"); it != attrs.end())
                out.dlls_build = it->second;
            if (auto it = attrs.find("installersystemversion"); it != attrs.end())
                out.installer_system_version = it->second;
            if (auto it = attrs.find("description"); it != attrs.end())
                out.description = it->second;
        } else if (tag == "prerequisite") {
            std::string_view inner = read_inner_text("prerequisite");
            split_sporemod_files(inner, out.prerequisites);
        } else if (tag == "component") {
            std::string comp_label;
            if (auto it = attrs.find("displayname"); it != attrs.end() && !it->second.empty())
                comp_label = it->second;
            else if (auto it2 = attrs.find("unique"); it2 != attrs.end() && !it2->second.empty())
                comp_label = it2->second;
            std::string_view inner = read_inner_text("component");
            if (!comp_label.empty()) {
                append_unique(out.components, comp_label);
            } else {
                split_sporemod_files(inner, out.components);
            }
        } else if (tag == "compatfile") {
            if (auto it = attrs.find("compattargetfilename"); it != attrs.end() && !it->second.empty())
                append_unique(out.compat_files, it->second);
            std::string_view inner = read_inner_text("compatfile");
            split_sporemod_files(inner, out.compat_files);
        }
    }

    if (!found_mod_root)
        return fail("ModInfo.xml missing root <mod> element");
    if (out.unique_id.empty() && out.display_name.empty())
        return fail("ModInfo.xml missing both unique and displayName attributes");
    return true;
}

ModManifest modinfo_to_manifest(const SporeModXmlInfo& xml)
{
    ModManifest m;
    std::string raw_id = !xml.unique_id.empty() ? xml.unique_id : xml.display_name;
    // Sanitize into a valid modsdk id (max 36 chars, [a-z0-9._-]).
    std::string sid;
    for (unsigned char uc : raw_id) {
        char c = (uc >= 'A' && uc <= 'Z') ? (char)(uc - 'A' + 'a') : (char)uc;
        bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
        if (!ok)
            c = '_';
        if (sid.empty() && !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9')))
            continue;
        if (c == '.' && !sid.empty() && sid.back() == '.')
            continue;
        sid.push_back(c);
        if (sid.size() >= 36)
            break;
    }
    while (!sid.empty() && sid.back() == '.')
        sid.pop_back();
    if (sid.size() < 2 || !is_valid_mod_id(sid))
        sid = "sporemod_pkg";
    m.id = sid;
    m.name = !xml.display_name.empty() ? xml.display_name : xml.unique_id;
    m.version = is_valid_mod_version(xml.version) ? xml.version : "1.0.0";
    m.description = xml.description;

    bool has_dll = !xml.dlls_build.empty();
    bool has_pkg = false;
    for (const auto& f : xml.prerequisites) {
        if (ends_with_ci(f, ".dll")) {
            has_dll = true;
            if (m.entry.empty())
                m.entry = f;
        } else if (ends_with_ci(f, ".package")) {
            has_pkg = true;
            m.packages.push_back(f);
        }
    }
    if (has_dll && has_pkg) {
        m.kind = ModKind::Hybrid;
        m.tier = ModTier::GameplaySync;
    } else if (has_dll) {
        m.kind = ModKind::ModApiBridge;
        m.tier = ModTier::GameplaySync;
    } else {
        m.kind = ModKind::Package;
        m.tier = ModTier::AssetCompat;
    }
    return m;
}

// ---------------------------------------------------------------- Dependency & Load-Order Engine

LoadOrderResult resolve_load_order(const std::vector<ModManifest>& mods, std::string_view coop_version)
{
    LoadOrderResult res;
    std::map<std::string, const ModManifest*> by_id;
    std::set<std::string> blocked_set;

    // 1. Validate IDs, detect duplicates, and check optional min_coop_version.
    for (const auto& m : mods) {
        if (!is_valid_mod_id(m.id)) {
            res.issues.push_back({LoadIssueKind::InvalidId, m.id, "", "", "invalid mod id: " + m.id});
            if (!m.id.empty())
                blocked_set.insert(m.id);
            continue;
        }
        if (by_id.count(m.id)) {
            res.issues.push_back({LoadIssueKind::DuplicateId, m.id, m.id, "", "duplicate mod id: " + m.id});
            blocked_set.insert(m.id);
            continue;
        }
        by_id[m.id] = &m;
        if (!coop_version.empty() && !m.min_coop_version.empty() &&
            !version_satisfies(coop_version, m.min_coop_version)) {
            res.issues.push_back({LoadIssueKind::CoopVersionTooOld, m.id, "", "",
                                  "requires SporeCoop >= " + m.min_coop_version + " (running " +
                                      std::string(coop_version) + ")"});
            blocked_set.insert(m.id);
        }
    }

    // 2. Detect exclusive claims conflicts (Ribosome discipline: neither conflicting mod loads).
    std::map<std::string, std::vector<std::string>> claim_owners;
    for (const auto& [id, mp] : by_id) {
        if (blocked_set.count(id))
            continue;
        std::set<std::string> seen_claims;
        for (const auto& c : mp->claims) {
            std::string cl = ascii_lower(trim_ws(c));
            if (!cl.empty() && seen_claims.insert(cl).second)
                claim_owners[cl].push_back(id);
        }
    }
    for (auto& [claim, owners] : claim_owners) {
        if (owners.size() <= 1)
            continue;
        std::sort(owners.begin(), owners.end());
        for (size_t i = 0; i < owners.size(); i++) {
            const std::string& a = owners[i];
            const std::string& other = owners[i == 0 ? 1 : 0];
            res.issues.push_back({LoadIssueKind::ClaimsConflict, a, other, claim,
                                  "exclusive claim '" + claim + "' conflicts with " + other});
            blocked_set.insert(a);
        }
    }

    // 3. Check direct dependencies (missing or version mismatch) and propagate transitive blockage.
    for (const auto& [id, mp] : by_id) {
        if (blocked_set.count(id))
            continue;
        for (const auto& dep : mp->dependencies) {
            if (dep.optional)
                continue;
            auto it = by_id.find(dep.id);
            if (it == by_id.end()) {
                res.issues.push_back({LoadIssueKind::MissingDependency, id, dep.id, "",
                                      "missing required dependency '" + dep.id + "'"});
                blocked_set.insert(id);
            } else if (!dep.min_version.empty() && !version_satisfies(it->second->version, dep.min_version)) {
                res.issues.push_back({LoadIssueKind::VersionMismatch, id, dep.id, "",
                                      "dependency '" + dep.id + "' version " + it->second->version +
                                          " does not satisfy >= " + dep.min_version});
                blocked_set.insert(id);
            }
        }
    }

    // Propagate blockage if a required dependency itself was blocked (e.g. claims conflict / bad dep).
    bool changed = true;
    while (changed) {
        changed = false;
        for (const auto& [id, mp] : by_id) {
            if (blocked_set.count(id))
                continue;
            for (const auto& dep : mp->dependencies) {
                if (dep.optional)
                    continue;
                if (blocked_set.count(dep.id)) {
                    res.issues.push_back({LoadIssueKind::MissingDependency, id, dep.id, "",
                                          "required dependency '" + dep.id + "' is blocked"});
                    blocked_set.insert(id);
                    changed = true;
                    break;
                }
            }
        }
    }

    // 4. Build DAG over active (non-blocked) mods.
    std::vector<std::string> active;
    active.reserve(by_id.size());
    for (const auto& [id, _] : by_id)
        if (!blocked_set.count(id))
            active.push_back(id);
    std::set<std::string> active_set(active.begin(), active.end());

    std::map<std::string, std::set<std::string>> adj;
    std::map<std::string, size_t> indeg;
    for (const auto& id : active)
        indeg[id] = 0;

    auto add_edge = [&](const std::string& before, const std::string& after) {
        if (!active_set.count(before) || !active_set.count(after))
            return;
        if (adj[before].insert(after).second)
            indeg[after]++;
    };

    for (const auto& id : active) {
        const ModManifest& m = *by_id[id];
        for (const auto& dep : m.dependencies) {
            if (active_set.count(dep.id))
                add_edge(dep.id, id);
        }
        for (const auto& after_id : m.load_after) {
            if (active_set.count(after_id))
                add_edge(after_id, id);
        }
        for (const auto& before_id : m.load_before) {
            if (active_set.count(before_id))
                add_edge(id, before_id);
        }
    }

    // 5. Kahn's topological sort with alphabetical min-heap tie-breaking on mod id.
    std::priority_queue<std::string, std::vector<std::string>, std::greater<std::string>> ready;
    for (const auto& [id, deg] : indeg)
        if (deg == 0)
            ready.push(id);

    while (!ready.empty()) {
        std::string cur = ready.top();
        ready.pop();
        res.order.push_back(cur);
        for (const auto& nxt : adj[cur]) {
            if (--indeg[nxt] == 0)
                ready.push(nxt);
        }
    }

    // 6. Any remaining active nodes with indeg > 0 participate in (or depend on) a cycle.
    if (res.order.size() < active.size()) {
        std::vector<std::string> cyc;
        for (const auto& id : active)
            if (indeg[id] > 0)
                cyc.push_back(id);
        std::string list;
        for (size_t i = 0; i < cyc.size(); i++)
            list += (i ? ", " : "") + cyc[i];
        for (const auto& id : cyc) {
            blocked_set.insert(id);
            res.issues.push_back({LoadIssueKind::DependencyCycle, id, cyc.front(), "",
                                  "dependency/load-order cycle involving: " + list});
        }
    }

    res.blocked.assign(blocked_set.begin(), blocked_set.end());
    return res;
}

// ---------------------------------------------------------------- 3-Tier File Classifier

FileClassifyResult classify_file(std::string_view filename_or_path, bool in_sdk_mods_dir, bool in_mlibs_dir)
{
    FileClassifyResult r;
    std::string base = ascii_lower(path_basename(filename_or_path));
    if (base.empty())
        return r;

    // 13 vanilla/EP1/SporeCoop stock packages + user DBPF caches.
    static constexpr const char* kStockPackages[] = {
        "patchdata.package",         "spore_audio1.package",         "spore_audio2.package",
        "spore_content.package",     "spore_game.package",           "spore_graphics.package",
        "spore_pack_03.package",     "spore_ep1_content_01.package", "spore_ep1_content_02.package",
        "spore_ep1_data.package",    "spore_ep1_locale_01.package",  "spore_ep1_locale_02.package",
        "sporecoop.package",
    };
    static constexpr const char* kUserCachePackages[] = {
        "editorsaves.package", "graphicscache.package", "planets.package",
        "pollination.package", "rigblockinfo.package",
    };
    static constexpr const char* kBp1Packages[] = {
        "boosterpack_01.package", "bp1_data.package", "spore_bp1_content.package", "bp1_content.package",
    };
    static constexpr const char* kBp2Packages[] = {
        "bp2_data.package", "davosbp2_data.package", "boosterpack_02.package", "spore_bp2_data.package",
    };

    if (ends_with_ci(base, ".package")) {
        for (const char* p : kStockPackages) {
            if (base == p) {
                r.cls = FileClassification::StockPackage;
                r.suggested_kind = ModKind::Package;
                r.suggested_tier = ModTier::ClientOnly;
                r.is_stock = true;
                r.label = "Stock Game Package";
                return r;
            }
        }
        for (const char* p : kUserCachePackages) {
            if (base == p) {
                r.cls = FileClassification::StockPackage;
                r.suggested_kind = ModKind::Package;
                r.suggested_tier = ModTier::ClientOnly;
                r.is_stock = true;
                r.label = "Spore User Database";
                return r;
            }
        }
        if (base.rfind("graphicscache", 0) == 0) {
            r.cls = FileClassification::StockPackage;
            r.suggested_kind = ModKind::Package;
            r.suggested_tier = ModTier::ClientOnly;
            r.is_stock = true;
            r.label = "Spore Graphics Cache";
            return r;
        }
        for (const char* p : kBp1Packages) {
            if (base == p) {
                r.cls = FileClassification::DlcCreepyCute;
                r.suggested_kind = ModKind::Package;
                r.suggested_tier = ModTier::AssetCompat;
                r.is_stock = true;
                r.label = "DLC: Creepy & Cute (BP1)";
                return r;
            }
        }
        for (const char* p : kBp2Packages) {
            if (base == p) {
                r.cls = FileClassification::DlcBotParts;
                r.suggested_kind = ModKind::Package;
                r.suggested_tier = ModTier::AssetCompat;
                r.is_stock = false;
                r.label = "DLC: Dr Pepper Bot Parts (BP2)";
                return r;
            }
        }
        r.cls = FileClassification::CustomPackage;
        r.suggested_kind = ModKind::Package;
        r.suggested_tier = ModTier::AssetCompat;
        r.label = "Custom DBPF Package";
        return r;
    }

    if (ends_with_ci(base, ".dll")) {
        // Known crash hazards (RTSS overlay hook, Nahimic, Fraps).
        if (base == "rtsshooks.dll" || base == "rtsshooks64.dll" || base.rfind("rtsshooks", 0) == 0 ||
            base.rfind("nahimicosd", 0) == 0 || base == "fraps32.dll" || base == "fraps64.dll") {
            r.cls = FileClassification::CrashHazard;
            r.suggested_kind = ModKind::ExternalLoader;
            r.suggested_tier = ModTier::ClientOnly;
            r.is_hazard = true;
            r.label = (base.rfind("rtss", 0) == 0) ? "Crash Hazard: RivaTuner / RTSS Hook"
                                                   : "Crash Hazard: External Overlay Hook";
            return r;
        }
        // Known external mod loaders (Ribosome, SporeModAPI, SporeModLoader).
        if (base == "ribosome.dll" || base == "ribosome_core.dll") {
            r.cls = FileClassification::ExternalLoader;
            r.suggested_kind = ModKind::ExternalLoader;
            r.suggested_tier = ModTier::ClientOnly;
            r.label = "External Loader: Ribosome";
            return r;
        }
        if (base == "sporemodapi.dll" || base.rfind("sporemodapi-", 0) == 0 || base == "sporemodloader.dll") {
            r.cls = FileClassification::ExternalLoader;
            r.suggested_kind = ModKind::ExternalLoader;
            r.suggested_tier = ModTier::ClientOnly;
            r.label = (base == "sporemodloader.dll") ? "External Loader: SporeModLoader"
                                                     : "External Loader: Spore ModAPI";
            return r;
        }
        if (in_sdk_mods_dir) {
            r.cls = FileClassification::NativeSdkDll;
            r.suggested_kind = ModKind::SdkDll;
            r.suggested_tier = ModTier::GameplaySync;
            r.label = "SporeCoop Native SDK Mod";
            return r;
        }
        if (in_mlibs_dir || base == "dinput8.dll") {
            r.cls = FileClassification::ModApiDll;
            r.suggested_kind = ModKind::ModApiBridge;
            r.suggested_tier = ModTier::GameplaySync;
            r.label = "Spore ModAPI DLL";
            return r;
        }
        r.cls = FileClassification::ExternalLoader;
        r.suggested_kind = ModKind::ExternalLoader;
        r.suggested_tier = ModTier::ClientOnly;
        r.label = "External DLL";
        return r;
    }

    return r;
}

// ---------------------------------------------------------------- DBPF Smart TGI Classifier & Hasher

TgiCategory classify_tgi(uint32_t type, uint32_t group, uint32_t /*instance*/)
{
    using namespace tgi;
    switch (type) {
    case kTypeSpui:
    case kTypeRw4:
    case kTypeRaster:
    case kTypeDds:
    case kTypePng:
    case kTypeSns:
    case kTypeAudioBank:
    case kTypeLocale:
    case kTypeShader:
        return TgiCategory::CosmeticClientOnly;

    case kTypeProp:
        switch (group) {
        case kGroupUiStyle:
        case kGroupUiLayout:
        case kGroupCamera:
        case kGroupGraphics:
        case kGroupLighting:
        case kGroupAudioProp:
        case kGroupEditorBg:
        case kGroupSkinPaints:
        case kGroupCosmeticFx:
            return TgiCategory::CosmeticClientOnly;
        case kGroupCellParts:
        case kGroupCreatureParts:
        case kGroupBuildingParts:
        case kGroupVehicleParts:
        case kGroupOutfitterParts:
            return TgiCategory::AssetPart;
        default:
            return TgiCategory::GameplayCritical;
        }

    case kTypeEffDir:
        if (group == kGroupSkinPaints || group == kGroupCosmeticFx || group == kGroupUiStyle ||
            group == kGroupEditorBg)
            return TgiCategory::CosmeticClientOnly;
        return TgiCategory::GameplayCritical;

    case kTypeTuning:
    case kTypeBehavior:
    case kTypeXml:
        return TgiCategory::GameplayCritical;

    default:
        return TgiCategory::CosmeticClientOnly;
    }
}

static void fold_upe_audits(PackageHashSummary& out, uint64_t& gh, uint64_t& ah, uint64_t& ch,
                            const std::vector<PropAuditEntry>& upe_audits, bool& has_g, bool& has_a, bool& has_c)
{
    if (upe_audits.empty())
        return;
    std::vector<const PropAuditEntry*> sorted;
    sorted.reserve(upe_audits.size());
    for (const auto& e : upe_audits)
        sorted.push_back(&e);
    std::sort(sorted.begin(), sorted.end(), [](const PropAuditEntry* a, const PropAuditEntry* b) {
        return std::tie(a->group, a->instance, a->prop_id, a->value_bytes) <
               std::tie(b->group, b->instance, b->prop_id, b->value_bytes);
    });

    for (const PropAuditEntry* e : sorted) {
        TgiCategory cat = classify_tgi(tgi::kTypeProp, e->group, e->instance);
        uint64_t* target = &ch;
        if (cat == TgiCategory::GameplayCritical) {
            target = &gh;
            has_g = true;
        } else if (cat == TgiCategory::AssetPart) {
            target = &ah;
            has_a = true;
        } else {
            has_c = true;
        }
        // Domain tag 'U' distinguishes UPE post-init entries from on-disk DBPF records.
        const uint8_t tag = (uint8_t)'U';
        *target = fnv1a_64(&tag, 1, *target);
        fnv1a_64_u32(*target, e->group);
        fnv1a_64_u32(*target, e->instance);
        fnv1a_64_u32(*target, e->prop_id);
        fnv1a_64_bytes(*target, e->value_bytes.data(), e->value_bytes.size());
        out.upe_audit_entries++;
    }
}

namespace {
constexpr uint64_t kSeedGameplay = 0xCBF29CE484222325ull ^ 0x47414D45504C4159ull;
constexpr uint64_t kSeedAsset = 0xCBF29CE484222325ull ^ 0x4153534554504152ull;
constexpr uint64_t kSeedCosmetic = 0xCBF29CE484222325ull ^ 0x434F534D45544943ull;
} // namespace

TgiHashAccumulator::TgiHashAccumulator() : gh_(kSeedGameplay), ah_(kSeedAsset), ch_(kSeedCosmetic) {}

void TgiHashAccumulator::add_record(uint32_t type, uint32_t group, uint32_t instance, const uint8_t* data, size_t len)
{
    TgiCategory cat = classify_tgi(type, group, instance);
    uint64_t* target = &ch_;
    if (cat == TgiCategory::GameplayCritical) {
        target = &gh_;
        has_g_ = true;
        gameplay_records_++;
    } else if (cat == TgiCategory::AssetPart) {
        target = &ah_;
        has_a_ = true;
        asset_records_++;
    } else {
        has_c_ = true;
        cosmetic_records_++;
    }
    const uint8_t tag = (uint8_t)'R';
    *target = fnv1a_64(&tag, 1, *target);
    fnv1a_64_u32(*target, type);
    fnv1a_64_u32(*target, group);
    fnv1a_64_u32(*target, instance);
    fnv1a_64_bytes(*target, data, len);
}

void TgiHashAccumulator::add_upe_audits(const std::vector<PropAuditEntry>& upe_audits)
{
    PackageHashSummary tmp{};
    fold_upe_audits(tmp, gh_, ah_, ch_, upe_audits, has_g_, has_a_, has_c_);
    upe_audit_entries_ += tmp.upe_audit_entries;
}

PackageHashSummary TgiHashAccumulator::finish() const
{
    PackageHashSummary out;
    out.gameplay_records = gameplay_records_;
    out.asset_records = asset_records_;
    out.cosmetic_records = cosmetic_records_;
    out.upe_audit_entries = upe_audit_entries_;
    out.gameplay_hash = has_g_ ? gh_ : 0;
    out.asset_hash = has_a_ ? ah_ : 0;
    out.cosmetic_hash = has_c_ ? ch_ : 0;
    if (has_g_)
        out.inferred_tier = ModTier::GameplaySync;
    else if (has_a_)
        out.inferred_tier = ModTier::AssetCompat;
    else
        out.inferred_tier = ModTier::ClientOnly;
    return out;
}

void combine_package_and_upe_hashes(const std::vector<std::pair<uint64_t, uint64_t>>& pkg_gp_asset_hashes,
                                    const std::vector<PropAuditEntry>& upe_audits, uint64_t& out_gameplay_hash,
                                    uint64_t& out_asset_hash)
{
    std::vector<uint64_t> gp_hashes;
    std::vector<uint64_t> as_hashes;
    gp_hashes.reserve(pkg_gp_asset_hashes.size());
    as_hashes.reserve(pkg_gp_asset_hashes.size());
    for (const auto& [gh, ah] : pkg_gp_asset_hashes) {
        if (gh != 0)
            gp_hashes.push_back(gh);
        if (ah != 0)
            as_hashes.push_back(ah);
    }
    std::sort(gp_hashes.begin(), gp_hashes.end());
    std::sort(as_hashes.begin(), as_hashes.end());

    uint64_t gp = kSeedGameplay;
    uint64_t as = kSeedAsset;
    bool has_gp = false;
    bool has_as = false;
    for (uint64_t h : gp_hashes) {
        has_gp = true;
        fnv1a_64_u64(gp, h);
    }
    for (uint64_t h : as_hashes) {
        has_as = true;
        fnv1a_64_u64(as, h);
    }

    uint64_t ch_unused = kSeedCosmetic;
    bool has_c_unused = false;
    PackageHashSummary tmp{};
    fold_upe_audits(tmp, gp, as, ch_unused, upe_audits, has_gp, has_as, has_c_unused);

    out_gameplay_hash = has_gp ? gp : 0ull;
    out_asset_hash = has_as ? as : 0ull;
}

PackageHashSummary hash_tgi_records(const std::vector<dbpf::Record>& records,
                                    const std::vector<PropAuditEntry>& upe_audits)
{
    std::vector<const dbpf::Record*> sorted;
    sorted.reserve(records.size());
    for (const auto& r : records)
        sorted.push_back(&r);
    std::sort(sorted.begin(), sorted.end(), [](const dbpf::Record* a, const dbpf::Record* b) {
        return std::tie(a->key.type, a->key.group, a->key.instance) <
               std::tie(b->key.type, b->key.group, b->key.instance);
    });

    TgiHashAccumulator acc;
    for (const dbpf::Record* r : sorted)
        acc.add_record(r->key.type, r->key.group, r->key.instance, r->data.data(), r->data.size());
    acc.add_upe_audits(upe_audits);
    return acc.finish();
}

bool hash_dbpf_package(const std::vector<uint8_t>& package_bytes, PackageHashSummary& out,
                       const std::vector<PropAuditEntry>& upe_audits)
{
    out = PackageHashSummary{};
    dbpf::Package pk;
    if (!pk.load(package_bytes))
        return false;
    std::vector<dbpf::Record> recs;
    recs.reserve(pk.entries().size());
    for (const auto& en : pk.entries()) {
        dbpf::Record rec;
        rec.key = en.key;
        if (!pk.read(en, rec.data))
            return false;
        recs.push_back(std::move(rec));
    }
    out = hash_tgi_records(recs, upe_audits);
    return true;
}

uint64_t compute_required_set_hash(const std::vector<wire::mods::ModManifestEntry>& entries,
                                   const std::vector<PropAuditEntry>& upe_audits)
{
    std::vector<const wire::mods::ModManifestEntry*> req;
    for (const auto& e : entries) {
        if ((e.flags & wire::mods::EF_ENABLED) && e.tier == (uint8_t)ModTier::GameplaySync)
            req.push_back(&e);
    }
    std::sort(req.begin(), req.end(), [](const wire::mods::ModManifestEntry* a, const wire::mods::ModManifestEntry* b) {
        return std::tie(a->id, a->version, a->kind, a->content_hash64) <
               std::tie(b->id, b->version, b->kind, b->content_hash64);
    });

    std::vector<const PropAuditEntry*> gp_audits;
    for (const auto& a : upe_audits) {
        if (classify_tgi(tgi::kTypeProp, a.group, a.instance) == TgiCategory::GameplayCritical)
            gp_audits.push_back(&a);
    }
    std::sort(gp_audits.begin(), gp_audits.end(), [](const PropAuditEntry* a, const PropAuditEntry* b) {
        return std::tie(a->group, a->instance, a->prop_id, a->value_bytes) <
               std::tie(b->group, b->instance, b->prop_id, b->value_bytes);
    });

    if (req.empty() && gp_audits.empty())
        return 0;

    uint64_t h = 0xCBF29CE484222325ull ^ 0x5245515345543634ull;
    fnv1a_64_u32(h, (uint32_t)req.size());
    for (const auto* e : req) {
        const uint8_t tag = (uint8_t)'M';
        h = fnv1a_64(&tag, 1, h);
        fnv1a_64_lenstr(h, e->id);
        fnv1a_64_lenstr(h, e->version);
        h = fnv1a_64(&e->kind, 1, h);
        fnv1a_64_u64(h, e->content_hash64);
    }
    fnv1a_64_u32(h, (uint32_t)gp_audits.size());
    for (const auto* a : gp_audits) {
        const uint8_t tag = (uint8_t)'U';
        h = fnv1a_64(&tag, 1, h);
        fnv1a_64_u32(h, a->group);
        fnv1a_64_u32(h, a->instance);
        fnv1a_64_u32(h, a->prop_id);
        fnv1a_64_bytes(h, a->value_bytes.data(), a->value_bytes.size());
    }
    // Avoid colliding with the "no required mods" sentinel 0.
    return h == 0 ? 1ull : h;
}

net::ModHandshakeDigest build_handshake_digest(const std::vector<wire::mods::ModManifestEntry>& entries,
                                               MismatchPolicy policy,
                                               const std::vector<PropAuditEntry>& upe_audits)
{
    net::ModHandshakeDigest d;
    d.mod_proto_ver = net::ModHandshakeDigest::kCurrentProtoVer;
    d.policy_flags = (uint16_t)policy;
    uint32_t req = 0, opt = 0;
    for (const auto& e : entries) {
        if (!(e.flags & wire::mods::EF_ENABLED))
            continue;
        if (e.tier == (uint8_t)ModTier::GameplaySync)
            req++;
        else
            opt++;
    }
    d.required_count = (uint16_t)std::min<uint32_t>(req, 0xFFFFu);
    d.optional_count = (uint16_t)std::min<uint32_t>(opt, 0xFFFFu);
    d.required_set_hash = compute_required_set_hash(entries, upe_audits);
    return d;
}

bool evaluate_strict_handshake(const net::ModHandshakeDigest& local, bool peer_has_mods,
                               const net::ModHandshakeDigest& peer, std::string& reject_reason)
{
    if (!peer_has_mods) {
        if (local.required_count == 0 && local.required_set_hash == 0)
            return true; // Compatible with legacy 0.8.6-0.8.18 vanilla peers only when no required mods or gameplay audits exist
        if (local.required_count > 0) {
            reject_reason = "host requires " + std::to_string(local.required_count) +
                            " gameplay mod(s) under Strict policy; update SporeCoop and install the host's mod list";
        } else {
            reject_reason =
                "host has active gameplay property overrides under Strict policy; update SporeCoop and install the host's mod list";
        }
        return false;
    }

    if (peer.required_count == local.required_count && peer.required_set_hash == local.required_set_hash)
        return true;

    if (local.required_count == 0 && local.required_set_hash == 0) {
        if (peer.required_count > 0) {
            reject_reason = "host runs vanilla (strict mod policy), guest has " +
                            std::to_string(peer.required_count) + " required mod(s)";
        } else {
            reject_reason = "host runs vanilla (strict mod policy), guest has active gameplay property overrides";
        }
        return false;
    }
    if (local.required_count == 0 && peer.required_count == 0) {
        reject_reason = "gameplay property override mismatch under Strict host policy";
        return false;
    }
    reject_reason = "required mod list mismatch under Strict host policy (host requires " +
                    std::to_string(local.required_count) + " mod(s))";
    return false;
}

uint32_t end_path_to_sdk_reason(uint8_t end_path, bool was_kicked)
{
    // coop_core::EndPath: 0=Leave, 1=Unload, 2=Restart, 3=Disconnect
    switch (end_path) {
    case 0u: return kSdkSessionEndLeave;
    case 1u: return kSdkSessionEndUnload;
    case 2u: return kSdkSessionEndLeave;
    case 3u: return was_kicked ? kSdkSessionEndKicked : kSdkSessionEndDisconnect;
    default: return kSdkSessionEndDisconnect;
    }
}

size_t utf8_cut_bytes_sv(std::string_view src, size_t max_bytes)
{
    if (max_bytes == 0 || src.empty())
        return 0;
    const size_t limit = std::min(src.size(), max_bytes);
    size_t i = 0;
    while (i < limit) {
        const unsigned char c = static_cast<unsigned char>(src[i]);
        size_t cp_len = 1;
        if (c < 0x80u) {
            cp_len = 1;
        } else if ((c & 0xE0u) == 0xC0u) {
            cp_len = 2;
        } else if ((c & 0xF0u) == 0xE0u) {
            cp_len = 3;
        } else if ((c & 0xF8u) == 0xF0u) {
            cp_len = 4;
        } else {
            cp_len = 1;
        }
        if (i + cp_len > limit)
            break;
        bool cont_ok = true;
        for (size_t k = 1; k < cp_len; k++) {
            if ((static_cast<unsigned char>(src[i + k]) & 0xC0u) != 0x80u) {
                cont_ok = false;
                break;
            }
        }
        if (!cont_ok) {
            i += 1u;
            continue;
        }
        i += cp_len;
    }
    return i;
}

size_t copy_utf8_trunc(char* dst, size_t cap, std::string_view src)
{
    if (!dst || cap == 0)
        return 0;
    const size_t n = utf8_cut_bytes_sv(src, cap - 1u);
    if (n > 0)
        std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
    return n;
}

std::vector<std::string> encode_disabled_id_chunks(const std::set<std::string>& ids, size_t max_chunk_chars)
{
    std::vector<std::string> chunks;
    if (max_chunk_chars == 0)
        max_chunk_chars = kDisabledChunkMaxChars;
    std::string cur;
    for (const auto& id : ids) {
        if (id.empty())
            continue;
        const size_t add_len = cur.empty() ? id.size() : (1u + id.size());
        if (!cur.empty() && cur.size() + add_len > max_chunk_chars) {
            chunks.push_back(std::move(cur));
            cur.clear();
        }
        if (!cur.empty())
            cur.push_back(',');
        cur += id;
    }
    if (!cur.empty())
        chunks.push_back(std::move(cur));
    return chunks;
}

void decode_disabled_id_csv(std::string_view csv, std::set<std::string>& out)
{
    size_t i = 0;
    while (i < csv.size()) {
        size_t j = csv.find(',', i);
        if (j == std::string_view::npos)
            j = csv.size();
        std::string_view tok = trim_ws(csv.substr(i, j - i));
        if (!tok.empty())
            out.insert(std::string(tok));
        if (j == csv.size())
            break;
        i = j + 1;
    }
}

StoreCacheBinding::HydrateAction StoreCacheBinding::decide_hydrate(bool store_open, uint32_t cur_serial,
                                                                   std::string_view cur_world, bool from_opened_cb)
{
    if (!store_open || cur_serial == 0 || cur_world.empty()) {
        if (from_opened_cb)
            awaiting_tick = false;
        if (!world.empty() || serial != 0)
            return HydrateAction::ClearClosed;
        return HydrateAction::None;
    }
    if (from_opened_cb) {
        const bool was_awaiting = awaiting_tick;
        awaiting_tick = false;
        if (!was_awaiting && serial == 0 && world.empty())
            return HydrateAction::MergeUnbound;
        if (serial == cur_serial && world == cur_world)
            return HydrateAction::None;
        return HydrateAction::ClearAndLoad;
    }
    if (awaiting_tick)
        return HydrateAction::None;
    if (serial == cur_serial && world == cur_world)
        return HydrateAction::None;
    return HydrateAction::ClearAndLoad;
}

void StoreCacheBinding::commit_hydrated(uint32_t cur_serial, std::string_view cur_world)
{
    serial = cur_serial;
    world.assign(cur_world.data(), cur_world.size());
    awaiting_tick = false;
}

void StoreCacheBinding::commit_closed()
{
    serial = 0;
    world.clear();
}

DepCheckResult check_runtime_dep_activation(const ModManifest& mod,
                                            const std::map<std::string, DepActivationState>& dep_states)
{
    DepCheckResult res;
    bool any_pending_pkg = false;
    for (const auto& dep : mod.dependencies) {
        if (dep.optional)
            continue;
        auto it = dep_states.find(dep.id);
        DepActivationState st = (it == dep_states.end()) ? DepActivationState::Missing : it->second;
        if (st == DepActivationState::Active)
            continue;
        if (st == DepActivationState::PendingPackage) {
            any_pending_pkg = true;
            continue;
        }
        res.ready = false;
        res.deferred_for_package = false;
        res.failed_dep_id = dep.id;
        res.reason = (st == DepActivationState::Failed)
                         ? ("Required dependency '" + dep.id + "' failed to load")
                         : ("Required dependency '" + dep.id + "' is not active");
        return res;
    }
    if (any_pending_pkg) {
        res.ready = false;
        res.deferred_for_package = true;
    }
    return res;
}

// ---------------------------------------------------------------- Peer Compatibility Diff Engine

const char* peer_mod_status_name(PeerModStatus s)
{
    switch (s) {
    case PeerModStatus::Matched: return "Matched";
    case PeerModStatus::Missing: return "Missing";
    case PeerModStatus::Extra: return "Extra";
    case PeerModStatus::VersionMismatch: return "VersionMismatch";
    case PeerModStatus::HashMismatch: return "HashMismatch";
    case PeerModStatus::ClientOnly: return "ClientOnly";
    }
    return "Unknown";
}

const char* overall_match_status_name(OverallMatchStatus s)
{
    switch (s) {
    case OverallMatchStatus::Matched: return "Matched";
    case OverallMatchStatus::ClientOnlyDiffs: return "ClientOnlyDiffs";
    case OverallMatchStatus::OptionalDiffs: return "OptionalDiffs";
    case OverallMatchStatus::Mismatch: return "Mismatch";
    }
    return "Unknown";
}

ModMatchReport compute_mod_diff(const std::vector<wire::mods::ModManifestEntry>& host_mods,
                                const std::vector<wire::mods::ModManifestEntry>& peer_mods, MismatchPolicy policy)
{
    ModMatchReport rep;
    rep.policy = policy;

    std::map<std::string, const wire::mods::ModManifestEntry*> hmap, pmap;
    std::set<std::string> all_ids;
    for (const auto& e : host_mods) {
        if (e.flags & wire::mods::EF_ENABLED) {
            hmap[e.id] = &e;
            all_ids.insert(e.id);
        }
    }
    for (const auto& e : peer_mods) {
        if (e.flags & wire::mods::EF_ENABLED) {
            pmap[e.id] = &e;
            all_ids.insert(e.id);
        }
    }

    auto promote = [&](OverallMatchStatus st) {
        if ((uint8_t)st > (uint8_t)rep.overall_status)
            rep.overall_status = st;
    };

    for (const auto& id : all_ids) {
        auto hit = hmap.find(id);
        auto pit = pmap.find(id);
        const wire::mods::ModManifestEntry* h = (hit != hmap.end()) ? hit->second : nullptr;
        const wire::mods::ModManifestEntry* p = (pit != pmap.end()) ? pit->second : nullptr;

        ModDiffEntry d;
        d.id = id;
        if (h && !p) {
            d.kind = static_cast<ModKind>(h->kind);
            d.tier = static_cast<ModTier>(h->tier);
            d.host_version = h->version;
            d.host_hash64 = h->content_hash64;
            if (d.tier == ModTier::ClientOnly) {
                d.status = PeerModStatus::ClientOnly;
                rep.client_only_diff_count++;
                promote(OverallMatchStatus::ClientOnlyDiffs);
            } else if (d.tier == ModTier::AssetCompat) {
                d.status = PeerModStatus::Missing;
                rep.optional_diff_count++;
                promote(OverallMatchStatus::OptionalDiffs);
            } else {
                d.status = PeerModStatus::Missing;
                d.blocking = (policy == MismatchPolicy::Strict);
                rep.mismatch_count++;
                promote(OverallMatchStatus::Mismatch);
            }
        } else if (!h && p) {
            d.kind = static_cast<ModKind>(p->kind);
            d.tier = static_cast<ModTier>(p->tier);
            d.peer_version = p->version;
            d.peer_hash64 = p->content_hash64;
            if (d.tier == ModTier::ClientOnly) {
                d.status = PeerModStatus::ClientOnly;
                rep.client_only_diff_count++;
                promote(OverallMatchStatus::ClientOnlyDiffs);
            } else if (d.tier == ModTier::AssetCompat) {
                d.status = PeerModStatus::Extra;
                rep.optional_diff_count++;
                promote(OverallMatchStatus::OptionalDiffs);
            } else {
                d.status = PeerModStatus::Extra;
                d.blocking = (policy == MismatchPolicy::Strict);
                rep.mismatch_count++;
                promote(OverallMatchStatus::Mismatch);
            }
        } else {
            d.kind = static_cast<ModKind>(h->kind);
            d.tier = (ModTier)std::max(h->tier, p->tier);
            d.host_version = h->version;
            d.peer_version = p->version;
            d.host_hash64 = h->content_hash64;
            d.peer_hash64 = p->content_hash64;

            bool ver_diff = (h->version != p->version);
            bool hash_diff = (h->content_hash64 != 0 && p->content_hash64 != 0 && h->content_hash64 != p->content_hash64);
            if (!ver_diff && !hash_diff) {
                d.status = PeerModStatus::Matched;
                rep.matched_count++;
            } else if (d.tier == ModTier::ClientOnly) {
                d.status = PeerModStatus::ClientOnly;
                rep.client_only_diff_count++;
                promote(OverallMatchStatus::ClientOnlyDiffs);
            } else {
                d.status = ver_diff ? PeerModStatus::VersionMismatch : PeerModStatus::HashMismatch;
                if (d.tier == ModTier::AssetCompat) {
                    rep.optional_diff_count++;
                    promote(OverallMatchStatus::OptionalDiffs);
                } else {
                    d.blocking = (policy == MismatchPolicy::Strict);
                    rep.mismatch_count++;
                    promote(OverallMatchStatus::Mismatch);
                }
            }
        }
        rep.entries.push_back(std::move(d));
    }

    rep.allow_join = !(policy == MismatchPolicy::Strict && rep.mismatch_count > 0);

    char buf[160];
    if (rep.overall_status == OverallMatchStatus::Matched) {
        std::snprintf(buf, sizeof buf, "All %u mod(s) matched", rep.matched_count);
    } else if (rep.overall_status == OverallMatchStatus::ClientOnlyDiffs) {
        std::snprintf(buf, sizeof buf, "Matched (%u client-only diff(s))", rep.client_only_diff_count);
    } else if (rep.overall_status == OverallMatchStatus::OptionalDiffs) {
        std::snprintf(buf, sizeof buf, "%u optional asset diff(s) (fallback active)", rep.optional_diff_count);
    } else {
        std::snprintf(buf, sizeof buf, "%u required mod mismatch(es) (policy: %s, join: %s)", rep.mismatch_count,
                      mismatch_policy_name(policy), rep.allow_join ? "allowed" : "blocked");
    }
    rep.summary = buf;
    return rep;
}

std::string format_modlist_clipboard(const std::vector<wire::mods::ModManifestEntry>& mods,
                                     std::string_view coop_version, const ModMatchReport* report)
{
    std::string out = "SporeCoop Modlist";
    if (!coop_version.empty())
        out += " (" + std::string(coop_version) + ")";
    out += "\n";

    std::vector<const wire::mods::ModManifestEntry*> enabled;
    for (const auto& m : mods)
        if (m.flags & wire::mods::EF_ENABLED)
            enabled.push_back(&m);

    std::sort(enabled.begin(), enabled.end(),
              [](const wire::mods::ModManifestEntry* a, const wire::mods::ModManifestEntry* b) {
                  if (a->tier != b->tier)
                      return a->tier > b->tier; // GameplaySync first, then AssetCompat, then ClientOnly
                  return a->id < b->id;
              });

    if (enabled.empty()) {
        out += "- Vanilla (no active mods)\n";
    } else {
        for (const auto* m : enabled) {
            char hbuf[24];
            std::snprintf(hbuf, sizeof hbuf, "%08x", (uint32_t)(m->content_hash64 & 0xFFFFFFFFull));
            out += "- " + m->id + " v" + (m->version.empty() ? std::string("0.0.0") : m->version) + " [" +
                   mod_tier_name(static_cast<ModTier>(m->tier)) + " | " +
                   mod_kind_name(static_cast<ModKind>(m->kind)) + " | #" + hbuf + "]\n";
        }
    }

    if (report) {
        out += "Status: " + report->summary + "\n";
        for (const auto& e : report->entries) {
            if (e.status == PeerModStatus::Matched)
                continue;
            out += "  * " + e.id + ": " + peer_mod_status_name(e.status);
            if (!e.host_version.empty() || !e.peer_version.empty()) {
                out += " (host=" + (e.host_version.empty() ? std::string("-") : e.host_version) +
                       ", peer=" + (e.peer_version.empty() ? std::string("-") : e.peer_version) + ")";
            }
            out += "\n";
        }
    }
    return out;
}

// ---------------------------------------------------------------- Per-Mod + Per-Peer Rate Limiter

ModNetLimiter::ModNetLimiter(double bytes_per_sec, double burst_bytes, double packets_per_sec, double packet_burst,
                             double peer_bytes_per_sec, double peer_burst_bytes, double peer_packets_per_sec,
                             double peer_packet_burst)
    : bytes_per_sec_(std::max(0.0, bytes_per_sec)),
      burst_bytes_(std::max(0.0, burst_bytes)),
      packets_per_sec_(std::max(0.0, packets_per_sec)),
      packet_burst_(std::max(0.0, packet_burst)),
      peer_bytes_per_sec_(std::max(bytes_per_sec_, std::max(0.0, peer_bytes_per_sec))),
      peer_burst_bytes_(std::max(burst_bytes_, std::max(0.0, peer_burst_bytes))),
      peer_packets_per_sec_(std::max(packets_per_sec_, std::max(0.0, peer_packets_per_sec))),
      peer_packet_burst_(std::max(packet_burst_, std::max(0.0, peer_packet_burst)))
{
}

size_t ModNetLimiter::peer_bucket_count(uint8_t peer_id) const
{
    size_t count = 0;
    for (const auto& [k, _] : buckets_)
        if (k.peer_id == peer_id)
            count++;
    return count;
}

void ModNetLimiter::evict_oldest_for_peer(uint8_t peer_id)
{
    size_t count = 0;
    auto oldest = buckets_.end();
    for (auto it = buckets_.begin(); it != buckets_.end(); ++it) {
        if (it->first.peer_id != peer_id)
            continue;
        count++;
        if (oldest == buckets_.end() || it->second.last_refill_sec < oldest->second.last_refill_sec)
            oldest = it;
    }
    if (count >= kMaxBucketsPerPeer && oldest != buckets_.end())
        buckets_.erase(oldest);
}

void ModNetLimiter::evict_oldest_if_full()
{
    if (buckets_.size() < kMaxBuckets)
        return;
    auto oldest = buckets_.begin();
    for (auto it = buckets_.begin(); it != buckets_.end(); ++it) {
        if (it->second.last_refill_sec < oldest->second.last_refill_sec)
            oldest = it;
    }
    if (oldest != buckets_.end())
        buckets_.erase(oldest);
}

bool ModNetLimiter::allow(uint8_t peer_id, uint32_t mod_id_hash, size_t packet_bytes, double now_sec)
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;

    // 1. Mandatory per-peer aggregate cap checked BEFORE per-(peer, mod) bucket lookup/allocation
    //    so spraying random mod_id_hash values cannot bypass rate limiting or evict honest peers.
    auto pit = peer_buckets_.find(peer_id);
    if (pit == peer_buckets_.end()) {
        Bucket fresh;
        fresh.byte_tokens = peer_burst_bytes_;
        fresh.pkt_tokens = peer_packet_burst_;
        fresh.last_refill_sec = now_sec;
        fresh.initialized = true;
        pit = peer_buckets_.emplace(peer_id, fresh).first;
    }
    Bucket& pb = pit->second;
    if (now_sec > pb.last_refill_sec) {
        double dt = now_sec - pb.last_refill_sec;
        pb.byte_tokens = std::min(peer_burst_bytes_, pb.byte_tokens + dt * peer_bytes_per_sec_);
        pb.pkt_tokens = std::min(peer_packet_burst_, pb.pkt_tokens + dt * peer_packets_per_sec_);
        pb.last_refill_sec = now_sec;
    }

    const double need_bytes = (double)packet_bytes;
    if (need_bytes > peer_burst_bytes_ || pb.byte_tokens + 1e-9 < need_bytes || pb.pkt_tokens + 1e-9 < 1.0) {
        pb.dropped_packets++;
        pb.dropped_bytes += packet_bytes;
        total_dropped_packets_++;
        total_dropped_bytes_ += packet_bytes;
        return false;
    }

    // 2. Per-(peer, mod) bucket with strict per-peer bucket quota (kMaxBucketsPerPeer).
    BucketKey key{peer_id, mod_id_hash};
    auto it = buckets_.find(key);
    if (it == buckets_.end()) {
        evict_oldest_for_peer(peer_id);
        evict_oldest_if_full();
        Bucket fresh;
        fresh.byte_tokens = burst_bytes_;
        fresh.pkt_tokens = packet_burst_;
        fresh.last_refill_sec = now_sec;
        fresh.initialized = true;
        it = buckets_.emplace(key, fresh).first;
    }
    Bucket& b = it->second;
    if (now_sec > b.last_refill_sec) {
        double dt = now_sec - b.last_refill_sec;
        b.byte_tokens = std::min(burst_bytes_, b.byte_tokens + dt * bytes_per_sec_);
        b.pkt_tokens = std::min(packet_burst_, b.pkt_tokens + dt * packets_per_sec_);
        b.last_refill_sec = now_sec;
    }

    if (need_bytes > burst_bytes_ || b.byte_tokens + 1e-9 < need_bytes || b.pkt_tokens + 1e-9 < 1.0) {
        b.dropped_packets++;
        b.dropped_bytes += packet_bytes;
        total_dropped_packets_++;
        total_dropped_bytes_ += packet_bytes;
        return false;
    }

    pb.byte_tokens = std::max(0.0, pb.byte_tokens - need_bytes);
    pb.pkt_tokens = std::max(0.0, pb.pkt_tokens - 1.0);
    pb.accepted_packets++;
    pb.accepted_bytes += packet_bytes;

    b.byte_tokens = std::max(0.0, b.byte_tokens - need_bytes);
    b.pkt_tokens = std::max(0.0, b.pkt_tokens - 1.0);
    b.accepted_packets++;
    b.accepted_bytes += packet_bytes;
    total_accepted_packets_++;
    total_accepted_bytes_ += packet_bytes;
    return true;
}

void ModNetLimiter::forget_peer(uint8_t peer_id)
{
    peer_buckets_.erase(peer_id);
    for (auto it = buckets_.begin(); it != buckets_.end();) {
        if (it->first.peer_id == peer_id)
            it = buckets_.erase(it);
        else
            ++it;
    }
}

void ModNetLimiter::forget_mod(uint32_t mod_id_hash)
{
    for (auto it = buckets_.begin(); it != buckets_.end();) {
        if (it->first.mod_id_hash == mod_id_hash)
            it = buckets_.erase(it);
        else
            ++it;
    }
}

void ModNetLimiter::clear()
{
    peer_buckets_.clear();
    buckets_.clear();
    total_accepted_packets_ = 0;
    total_accepted_bytes_ = 0;
    total_dropped_packets_ = 0;
    total_dropped_bytes_ = 0;
}

ModNetLimiter::Stats ModNetLimiter::stats() const
{
    return {total_accepted_packets_, total_accepted_bytes_, total_dropped_packets_, total_dropped_bytes_,
            buckets_.size()};
}

bool ModNetLimiter::bucket_stats(uint8_t peer_id, uint32_t mod_id_hash, Stats& out) const
{
    auto it = buckets_.find({peer_id, mod_id_hash});
    if (it == buckets_.end())
        return false;
    out = {it->second.accepted_packets, it->second.accepted_bytes, it->second.dropped_packets,
           it->second.dropped_bytes, 1};
    return true;
}

// ---------------------------------------------------------------- Per-Peer Manifest Rate Limiter

ModManifestLimiter::ModManifestLimiter(double packets_per_sec, double burst)
    : packets_per_sec_(std::max(0.0, packets_per_sec)), burst_(std::max(0.0, burst))
{
}

bool ModManifestLimiter::allow(uint8_t peer_id, double now_sec)
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;
    auto it = peers_.find(peer_id);
    if (it == peers_.end()) {
        it = peers_.emplace(peer_id, PeerBucket{burst_, now_sec}).first;
    }
    PeerBucket& b = it->second;
    if (now_sec > b.last_refill_sec) {
        double dt = now_sec - b.last_refill_sec;
        b.tokens = std::min(burst_, b.tokens + dt * packets_per_sec_);
        b.last_refill_sec = now_sec;
    }
    if (b.tokens + 1e-9 < 1.0)
        return false;
    b.tokens = std::max(0.0, b.tokens - 1.0);
    return true;
}

void ModManifestLimiter::forget_peer(uint8_t peer_id) { peers_.erase(peer_id); }

void ModManifestLimiter::clear() { peers_.clear(); }

// ---------------------------------------------------------------- Paginated Manifest Rate Limiter

ManifestPageLimiter::ManifestPageLimiter(double pages_per_sec, double burst)
    : pages_per_sec_(std::max(0.0, pages_per_sec)), burst_(std::max(0.0, burst))
{
}

bool ManifestPageLimiter::allow(uint8_t peer_id, double now_sec)
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;
    auto it = peers_.find(peer_id);
    if (it == peers_.end()) {
        if (peers_.size() >= kMaxPeers) {
            auto oldest = peers_.begin();
            for (auto jt = peers_.begin(); jt != peers_.end(); ++jt)
                if (jt->second.last_refill_sec < oldest->second.last_refill_sec)
                    oldest = jt;
            if (oldest != peers_.end())
                peers_.erase(oldest);
        }
        it = peers_.emplace(peer_id, PeerBucket{burst_, now_sec}).first;
    }
    PeerBucket& b = it->second;
    if (now_sec > b.last_refill_sec) {
        double dt = now_sec - b.last_refill_sec;
        b.tokens = std::min(burst_, b.tokens + dt * pages_per_sec_);
        b.last_refill_sec = now_sec;
    }
    if (b.tokens + 1e-9 < 1.0)
        return false;
    b.tokens = std::max(0.0, b.tokens - 1.0);
    return true;
}

void ManifestPageLimiter::forget_peer(uint8_t peer_id) { peers_.erase(peer_id); }

void ManifestPageLimiter::clear() { peers_.clear(); }

// ---------------------------------------------------------------- Dedicated Blob Transfer Rate Limiter

BlobTransferLimiter::BlobTransferLimiter(double bytes_per_sec, double burst_bytes)
    : bytes_per_sec_(std::max(0.0, bytes_per_sec)), burst_bytes_(std::max(0.0, burst_bytes))
{
}

bool BlobTransferLimiter::allow(uint8_t peer_id, size_t bytes, double now_sec)
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;
    auto it = peers_.find(peer_id);
    if (it == peers_.end()) {
        if (peers_.size() >= kMaxPeers) {
            auto oldest = peers_.begin();
            for (auto jt = peers_.begin(); jt != peers_.end(); ++jt)
                if (jt->second.last_refill_sec < oldest->second.last_refill_sec)
                    oldest = jt;
            if (oldest != peers_.end())
                peers_.erase(oldest);
        }
        it = peers_.emplace(peer_id, PeerBucket{burst_bytes_, now_sec}).first;
    }
    PeerBucket& b = it->second;
    if (now_sec > b.last_refill_sec) {
        double dt = now_sec - b.last_refill_sec;
        b.tokens = std::min(burst_bytes_, b.tokens + dt * bytes_per_sec_);
        b.last_refill_sec = now_sec;
    }
    const double need = (double)bytes;
    if (need > burst_bytes_ || b.tokens + 1e-9 < need) {
        dropped_chunks_++;
        dropped_bytes_ += bytes;
        return false;
    }
    b.tokens = std::max(0.0, b.tokens - need);
    accepted_chunks_++;
    accepted_bytes_ += bytes;
    return true;
}

void BlobTransferLimiter::forget_peer(uint8_t peer_id) { peers_.erase(peer_id); }

void BlobTransferLimiter::clear()
{
    peers_.clear();
    accepted_chunks_ = 0;
    accepted_bytes_ = 0;
    dropped_chunks_ = 0;
    dropped_bytes_ = 0;
}

BlobTransferLimiter::Stats BlobTransferLimiter::stats() const
{
    return {accepted_chunks_, accepted_bytes_, dropped_chunks_, dropped_bytes_, peers_.size()};
}

double BlobTransferLimiter::available_bytes(uint8_t peer_id, double now_sec) const
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;
    auto it = peers_.find(peer_id);
    if (it == peers_.end())
        return burst_bytes_;
    double tokens = it->second.tokens;
    if (now_sec > it->second.last_refill_sec)
        tokens = std::min(burst_bytes_, tokens + (now_sec - it->second.last_refill_sec) * bytes_per_sec_);
    return tokens;
}

// ---------------------------------------------------------------- BlobTransferAssembler

BlobTransferAssembler::Status BlobTransferAssembler::push_chunk(uint8_t sender_peer, const wire::mods::ModBlobMsg& msg,
                                                                double now_sec, CompletedBlob* completed_out)
{
    if (!std::isfinite(now_sec))
        now_sec = 0.0;

    if (msg.subkind != wire::mods::BLOB_CHUNK || !msg.valid_for_send())
        return Status::Rejected;

    const TransferKey key{sender_peer, msg.mod_id_hash, msg.blob_hash64};
    auto it = active_.find(key);
    const bool is_new = (it == active_.end());

    if (is_new) {
        if (active_.size() >= kMaxActiveBlobs)
            return Status::Rejected;
        // Validate single-chunk or first-chunk feasibility before allocating state.
        const size_t new_bytes = msg.payload.size();
        const uint16_t rem = (uint16_t)(msg.chunk_count - 1u);
        if (rem == 0) {
            if (new_bytes != msg.total_size)
                return Status::Rejected;
        } else {
            if (new_bytes + (size_t)rem > msg.total_size ||
                new_bytes + (size_t)rem * kChunkSize < msg.total_size)
                return Status::Rejected;
        }
        ActiveTransfer fresh;
        fresh.total_size = msg.total_size;
        fresh.chunk_count = msg.chunk_count;
        fresh.flags = msg.flags;
        fresh.last_activity_sec = now_sec;
        fresh.received.assign(msg.chunk_count, 0u);
        fresh.chunks.resize(msg.chunk_count);
        it = active_.emplace(key, std::move(fresh)).first;
    } else {
        ActiveTransfer& t = it->second;
        if (t.total_size != msg.total_size || t.chunk_count != msg.chunk_count || t.flags != msg.flags)
            return Status::Rejected;
        if (t.received[msg.chunk_index])
            return Status::Duplicate;

        const size_t new_bytes = t.received_bytes + msg.payload.size();
        const uint16_t rem = (uint16_t)(t.chunk_count - t.received_chunks - 1u);
        if (new_bytes > t.total_size)
            return Status::Rejected;
        if (rem == 0) {
            if (new_bytes != t.total_size) {
                active_.erase(it);
                return Status::Rejected;
            }
        } else {
            if (new_bytes + (size_t)rem > t.total_size ||
                new_bytes + (size_t)rem * kChunkSize < t.total_size)
                return Status::Rejected;
        }
    }

    ActiveTransfer& t = it->second;
    t.chunks[msg.chunk_index] = msg.payload;
    t.received[msg.chunk_index] = 1u;
    t.received_chunks++;
    t.received_bytes += msg.payload.size();
    t.last_activity_sec = now_sec;

    if (t.received_chunks < t.chunk_count)
        return Status::InProgress;

    std::vector<uint8_t> assembled;
    assembled.reserve(t.total_size);
    for (const auto& ch : t.chunks)
        assembled.insert(assembled.end(), ch.begin(), ch.end());

    const uint8_t flags = t.flags;
    const uint32_t expected_size = t.total_size;
    active_.erase(it);

    if (assembled.size() != expected_size)
        return Status::Rejected;

    const uint64_t actual_hash = content_hash64(assembled.data(), assembled.size());
    if (actual_hash != key.blob_hash64)
        return Status::HashMismatch;

    if (completed_out) {
        completed_out->sender_peer = sender_peer;
        completed_out->mod_id_hash = key.mod_id_hash;
        completed_out->blob_hash64 = key.blob_hash64;
        completed_out->flags = flags;
        completed_out->data = std::move(assembled);
    }
    return Status::Complete;
}

size_t BlobTransferAssembler::prune_stale(double now_sec, double max_age_sec)
{
    if (!std::isfinite(now_sec) || !std::isfinite(max_age_sec) || max_age_sec < 0.0)
        return 0;
    size_t removed = 0;
    for (auto it = active_.begin(); it != active_.end();) {
        if (now_sec - it->second.last_activity_sec >= max_age_sec) {
            it = active_.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    return removed;
}

size_t BlobTransferAssembler::forget_peer(uint8_t peer_id)
{
    size_t removed = 0;
    for (auto it = active_.begin(); it != active_.end();) {
        if (it->first.sender_peer == peer_id) {
            it = active_.erase(it);
            removed++;
        } else {
            ++it;
        }
    }
    return removed;
}

void BlobTransferAssembler::clear() { active_.clear(); }

bool BlobTransferAssembler::has_active(uint8_t sender_peer, uint32_t mod_id_hash, uint64_t blob_hash64) const
{
    return active_.find({sender_peer, mod_id_hash, blob_hash64}) != active_.end();
}

std::vector<wire::mods::ModBlobMsg> BlobTransferAssembler::split_blob(uint8_t sender_peer, uint8_t target_peer,
                                                                      uint32_t mod_id_hash, const uint8_t* data,
                                                                      size_t len, uint8_t flags, size_t chunk_size,
                                                                      uint64_t* out_hash64)
{
    std::vector<wire::mods::ModBlobMsg> out;
    if (!data || len == 0 || len > kMaxBlobBytes || mod_id_hash == 0 || (flags & ~wire::mods::BF_VALID_MASK) != 0)
        return out;
    size_t cs = std::clamp<size_t>(chunk_size, 1u, kChunkSize);
    size_t min_cs = (len + kMaxBlobChunks - 1u) / kMaxBlobChunks;
    if (cs < min_cs)
        cs = min_cs;
    if (cs > kChunkSize)
        return out;

    const uint64_t h = content_hash64(data, len);
    if (out_hash64)
        *out_hash64 = h;

    const uint16_t count = (uint16_t)((len + cs - 1u) / cs);
    out.reserve(count);
    for (uint16_t i = 0; i < count; i++) {
        size_t off = (size_t)i * cs;
        size_t n = std::min(cs, len - off);
        wire::mods::ModBlobMsg m;
        m.subkind = wire::mods::BLOB_CHUNK;
        m.flags = flags;
        m.sender_peer = sender_peer;
        m.target_peer = target_peer;
        m.mod_id_hash = mod_id_hash;
        m.blob_hash64 = h;
        m.total_size = (uint32_t)len;
        m.chunk_index = i;
        m.chunk_count = count;
        m.payload.assign(data + off, data + off + n);
        out.push_back(std::move(m));
    }
    return out;
}

// ---------------------------------------------------------------- ManifestPageAssembler

ManifestPageAssembler::Status ManifestPageAssembler::push_page(uint8_t peer_id, const wire::mods::ModManifestMsg& msg,
                                                               CompletedManifest* completed_out)
{
    if (msg.page_count == 0 || msg.page_count > kMaxPages || msg.page_index >= msg.page_count ||
        msg.entries.size() > wire::mods::kMaxManifestEntries || msg.total_entries > kMaxEntriesPerPeer) {
        return Status::Rejected;
    }

    const uint32_t eff_total =
        (msg.total_entries == 0 && msg.page_count == 1) ? (uint32_t)msg.entries.size() : msg.total_entries;
    if (eff_total < msg.entries.size() ||
        eff_total > (uint32_t)msg.page_count * (uint32_t)wire::mods::kMaxManifestEntries ||
        (msg.page_count == 1 && eff_total != msg.entries.size()) || (msg.page_count > 1 && eff_total == 0)) {
        return Status::Rejected;
    }

    auto fill_meta = [&](CompletedManifest& dst) {
        dst.sender_peer = peer_id;
        dst.msg_flags = msg.msg_flags;
        dst.mismatch_policy = msg.mismatch_policy;
        dst.diff_status = msg.diff_status;
        dst.mod_proto_ver = msg.mod_proto_ver;
        dst.required_count = msg.required_count;
        dst.optional_count = msg.optional_count;
        dst.required_set_hash = msg.required_set_hash;
        dst.status_text = msg.status_text;
        dst.manifest_seq = msg.manifest_seq;
    };

    // Fast path for single-page (including legacy v1.0) manifests.
    if (msg.page_count == 1) {
        pending_.erase(peer_id);
        if (completed_out) {
            *completed_out = CompletedManifest{};
            fill_meta(*completed_out);
            completed_out->entries = msg.entries;
        }
        return Status::Complete;
    }

    auto it = pending_.find(peer_id);
    if (it == pending_.end()) {
        if (pending_.size() >= kMaxPeers)
            return Status::Rejected;
        PendingManifest fresh;
        fresh.manifest_seq = msg.manifest_seq;
        fresh.page_count = msg.page_count;
        fresh.total_entries = eff_total;
        fresh.received.assign(msg.page_count, 0u);
        fresh.pages.resize(msg.page_count);
        it = pending_.emplace(peer_id, std::move(fresh)).first;
    } else if (it->second.manifest_seq != msg.manifest_seq) {
        // New manifest_seq resets cleanly.
        PendingManifest fresh;
        fresh.manifest_seq = msg.manifest_seq;
        fresh.page_count = msg.page_count;
        fresh.total_entries = eff_total;
        fresh.received.assign(msg.page_count, 0u);
        fresh.pages.resize(msg.page_count);
        it->second = std::move(fresh);
    } else {
        PendingManifest& st = it->second;
        if (st.page_count != msg.page_count || st.total_entries != eff_total)
            return Status::Rejected;
        if (st.received[msg.page_index])
            return Status::Duplicate;
    }

    PendingManifest& st = it->second;
    const size_t new_count = st.received_entries + msg.entries.size();
    if (new_count > kMaxEntriesPerPeer || new_count > st.total_entries)
        return Status::Rejected;
    if ((uint16_t)(st.received_pages + 1u) == st.page_count && new_count != st.total_entries) {
        pending_.erase(it);
        return Status::Rejected;
    }

    if (msg.page_index == 0 || (!st.has_page0_meta && st.received_pages == 0)) {
        fill_meta(st.meta);
        if (msg.page_index == 0)
            st.has_page0_meta = true;
    }

    st.pages[msg.page_index] = msg.entries;
    st.received[msg.page_index] = 1u;
    st.received_pages++;
    st.received_entries = new_count;

    if (st.received_pages < st.page_count)
        return Status::InProgress;

    if (completed_out) {
        *completed_out = std::move(st.meta);
        completed_out->entries.clear();
        completed_out->entries.reserve(st.received_entries);
        for (auto& page : st.pages) {
            for (auto& e : page)
                completed_out->entries.push_back(std::move(e));
        }
    }
    pending_.erase(it);
    return Status::Complete;
}

void ManifestPageAssembler::forget_peer(uint8_t peer_id) { pending_.erase(peer_id); }

void ManifestPageAssembler::clear() { pending_.clear(); }

std::vector<wire::mods::ModManifestMsg> ManifestPageAssembler::paginate(const wire::mods::ModManifestMsg& base,
                                                                        uint32_t manifest_seq)
{
    std::vector<wire::mods::ModManifestMsg> pages;
    const size_t total = std::min(base.entries.size(), kMaxEntriesPerPeer);
    if (total == 0) {
        wire::mods::ModManifestMsg p = base;
        p.entries.clear();
        p.page_index = 0;
        p.page_count = 1;
        p.total_entries = 0;
        p.manifest_seq = manifest_seq;
        pages.push_back(std::move(p));
        return pages;
    }
    const uint16_t page_count =
        (uint16_t)((total + wire::mods::kMaxManifestEntries - 1u) / wire::mods::kMaxManifestEntries);
    pages.reserve(page_count);
    for (uint16_t pi = 0; pi < page_count; pi++) {
        size_t start = (size_t)pi * wire::mods::kMaxManifestEntries;
        size_t end = std::min(total, start + wire::mods::kMaxManifestEntries);
        wire::mods::ModManifestMsg p = base;
        p.entries.assign(base.entries.begin() + (ptrdiff_t)start, base.entries.begin() + (ptrdiff_t)end);
        p.page_index = pi;
        p.page_count = page_count;
        p.total_entries = (uint32_t)total;
        p.manifest_seq = manifest_seq;
        pages.push_back(std::move(p));
    }
    return pages;
}

// ---------------------------------------------------------------- WorldObjectStore

wire::mods::WorldObjectPayload WorldObjectRecord::to_payload(uint8_t op) const
{
    wire::mods::WorldObjectPayload p;
    p.op = op;
    p.owner_peer = owner_peer;
    p.flags = flags;
    p.object_id = object_id;
    p.planet_id = planet_id;
    p.type_id = type_id;
    p.model_instance = model_instance;
    p.model_type = model_type;
    p.model_group = model_group;
    for (int i = 0; i < 3; i++)
        p.pos[i] = pos[i];
    for (int i = 0; i < 4; i++)
        p.rot[i] = rot[i];
    p.scale = scale;
    p.revision = revision;
    if (op != wire::mods::OBJ_OP_REMOVE && op != wire::mods::OBJ_OP_SNAPSHOT_END)
        p.custom_data = custom_data;
    return p;
}

WorldObjectRecord WorldObjectRecord::from_payload(uint32_t mod_id_hash, const wire::mods::WorldObjectPayload& p)
{
    WorldObjectRecord r;
    r.mod_id_hash = mod_id_hash;
    r.object_id = p.object_id;
    r.owner_peer = p.owner_peer;
    r.flags = p.flags;
    r.planet_id = p.planet_id;
    r.type_id = p.type_id;
    r.model_instance = p.model_instance;
    r.model_type = p.model_type;
    r.model_group = p.model_group;
    for (int i = 0; i < 3; i++)
        r.pos[i] = p.pos[i];
    for (int i = 0; i < 4; i++)
        r.rot[i] = p.rot[i];
    r.scale = p.scale;
    r.revision = p.revision;
    r.custom_data = p.custom_data;
    return r;
}

bool WorldObjectStore::upsert(const WorldObjectRecord& rec)
{
    if (rec.mod_id_hash == 0 || rec.object_id == 0 || rec.custom_data.size() > kMaxCustomBytes)
        return false;
    for (int i = 0; i < 3; i++)
        if (!std::isfinite(rec.pos[i]))
            return false;
    for (int i = 0; i < 4; i++)
        if (!std::isfinite(rec.rot[i]))
            return false;
    if (!std::isfinite(rec.scale) || rec.scale < 0.f)
        return false;

    const ObjectKey key{rec.mod_id_hash, rec.object_id};
    auto it = objects_.find(key);
    if (it != objects_.end()) {
        it->second = rec;
        return true;
    }
    if (objects_.size() >= kMaxTotal || mod_count(rec.mod_id_hash) >= kMaxPerMod)
        return false;
    objects_.emplace(key, rec);
    per_mod_count_[rec.mod_id_hash]++;
    return true;
}

bool WorldObjectStore::remove(uint32_t mod_id_hash, uint64_t object_id)
{
    auto it = objects_.find({mod_id_hash, object_id});
    if (it == objects_.end())
        return false;
    objects_.erase(it);
    auto mit = per_mod_count_.find(mod_id_hash);
    if (mit != per_mod_count_.end()) {
        if (mit->second <= 1)
            per_mod_count_.erase(mit);
        else
            mit->second--;
    }
    return true;
}

bool WorldObjectStore::get(uint32_t mod_id_hash, uint64_t object_id, WorldObjectRecord& out) const
{
    auto it = objects_.find({mod_id_hash, object_id});
    if (it == objects_.end())
        return false;
    out = it->second;
    return true;
}

std::vector<WorldObjectRecord> WorldObjectStore::list_by_planet(uint32_t planet_id, uint32_t mod_id_hash) const
{
    std::vector<WorldObjectRecord> out;
    if (mod_id_hash != 0) {
        for (auto it = objects_.lower_bound({mod_id_hash, 0ull});
             it != objects_.end() && it->first.mod_id_hash == mod_id_hash; ++it) {
            if (it->second.planet_id == planet_id)
                out.push_back(it->second);
        }
    } else {
        for (const auto& [_, rec] : objects_) {
            if (rec.planet_id == planet_id)
                out.push_back(rec);
        }
    }
    return out;
}

std::vector<WorldObjectRecord> WorldObjectStore::snapshot_all(uint32_t mod_id_hash) const
{
    std::vector<WorldObjectRecord> out;
    if (mod_id_hash != 0) {
        out.reserve(mod_count(mod_id_hash));
        for (auto it = objects_.lower_bound({mod_id_hash, 0ull});
             it != objects_.end() && it->first.mod_id_hash == mod_id_hash; ++it) {
            out.push_back(it->second);
        }
    } else {
        out.reserve(objects_.size());
        for (const auto& [_, rec] : objects_)
            out.push_back(rec);
    }
    return out;
}

size_t WorldObjectStore::clear_mod(uint32_t mod_id_hash)
{
    size_t removed = 0;
    auto it = objects_.lower_bound({mod_id_hash, 0ull});
    while (it != objects_.end() && it->first.mod_id_hash == mod_id_hash) {
        it = objects_.erase(it);
        removed++;
    }
    per_mod_count_.erase(mod_id_hash);
    return removed;
}

void WorldObjectStore::clear_all()
{
    objects_.clear();
    per_mod_count_.clear();
}

size_t WorldObjectStore::mod_count(uint32_t mod_id_hash) const
{
    auto it = per_mod_count_.find(mod_id_hash);
    return it != per_mod_count_.end() ? it->second : 0u;
}

size_t WorldObjectStore::peer_count(uint32_t mod_id_hash, uint8_t owner_peer) const
{
    size_t n = 0u;
    for (auto it = objects_.lower_bound({mod_id_hash, 0ull});
         it != objects_.end() && it->first.mod_id_hash == mod_id_hash; ++it) {
        if (it->second.owner_peer == owner_peer)
            n++;
    }
    return n;
}

size_t WorldObjectStore::non_host_count(uint32_t mod_id_hash) const
{
    size_t n = 0u;
    for (auto it = objects_.lower_bound({mod_id_hash, 0ull});
         it != objects_.end() && it->first.mod_id_hash == mod_id_hash; ++it) {
        if (it->second.owner_peer != 0u)
            n++;
    }
    return n;
}

// ---------------------------------------------------------------- CreationSidecarRegistry

wire::mods::CreationSidecarPayload CreationSidecarRecord::to_payload() const
{
    wire::mods::CreationSidecarPayload p;
    p.creation_instance = creation_instance;
    p.creation_type = creation_type;
    p.creation_group = creation_group;
    p.blob_hash64 = blob_hash64;
    p.blob_size = blob_size;
    p.revision = revision;
    p.flags = flags;
    p.mime_or_tag = mime_or_tag;
    p.metadata = metadata;
    return p;
}

CreationSidecarRecord CreationSidecarRecord::from_payload(uint32_t mod_id_hash,
                                                          const wire::mods::CreationSidecarPayload& p)
{
    CreationSidecarRecord r;
    r.mod_id_hash = mod_id_hash;
    r.creation_instance = p.creation_instance;
    r.creation_type = p.creation_type;
    r.creation_group = p.creation_group;
    r.blob_hash64 = p.blob_hash64;
    r.blob_size = p.blob_size;
    r.revision = p.revision;
    r.flags = p.flags;
    r.mime_or_tag = p.mime_or_tag;
    r.metadata = p.metadata;
    return r;
}

bool CreationSidecarRegistry::set(const CreationSidecarRecord& rec)
{
    if (rec.mod_id_hash == 0 || rec.creation_instance == 0 || rec.metadata.size() > kMaxMetaBytes ||
        rec.blob_size > wire::mods::kMaxBlobBytes || rec.mime_or_tag.size() > wire::mods::kMaxSidecarTagLen ||
        (rec.flags & ~wire::mods::SIDECAR_FLAG_VALID_MASK) != 0) {
        return false;
    }
    if ((rec.flags & wire::mods::SIDECAR_FLAG_HAS_BLOB) != 0 && rec.blob_hash64 == 0)
        return false;

    const SidecarKey key{rec.mod_id_hash, rec.creation_instance, rec.creation_group};
    auto it = records_.find(key);
    if (it != records_.end()) {
        it->second = rec;
        return true;
    }
    if (records_.size() >= kMaxTotal || mod_count(rec.mod_id_hash) >= kMaxPerMod)
        return false;
    records_.emplace(key, rec);
    per_mod_count_[rec.mod_id_hash]++;
    return true;
}

bool CreationSidecarRegistry::get(uint32_t mod_id_hash, uint32_t creation_inst, uint32_t creation_group,
                                  CreationSidecarRecord& out) const
{
    auto it = records_.find({mod_id_hash, creation_inst, creation_group});
    if (it == records_.end())
        return false;
    out = it->second;
    return true;
}

bool CreationSidecarRegistry::remove(uint32_t mod_id_hash, uint32_t creation_inst, uint32_t creation_group)
{
    auto it = records_.find({mod_id_hash, creation_inst, creation_group});
    if (it == records_.end())
        return false;
    records_.erase(it);
    auto mit = per_mod_count_.find(mod_id_hash);
    if (mit != per_mod_count_.end()) {
        if (mit->second <= 1)
            per_mod_count_.erase(mit);
        else
            mit->second--;
    }
    return true;
}

std::vector<CreationSidecarRecord> CreationSidecarRegistry::list_for_mod(uint32_t mod_id_hash) const
{
    std::vector<CreationSidecarRecord> out;
    out.reserve(mod_count(mod_id_hash));
    for (auto it = records_.lower_bound({mod_id_hash, 0u, 0u});
         it != records_.end() && it->first.mod_id_hash == mod_id_hash; ++it) {
        out.push_back(it->second);
    }
    return out;
}

size_t CreationSidecarRegistry::remove_mod(uint32_t mod_id_hash)
{
    size_t removed = 0;
    auto it = records_.lower_bound({mod_id_hash, 0u, 0u});
    while (it != records_.end() && it->first.mod_id_hash == mod_id_hash) {
        it = records_.erase(it);
        removed++;
    }
    per_mod_count_.erase(mod_id_hash);
    return removed;
}

void CreationSidecarRegistry::clear_all()
{
    records_.clear();
    per_mod_count_.clear();
}

size_t CreationSidecarRegistry::mod_count(uint32_t mod_id_hash) const
{
    auto it = per_mod_count_.find(mod_id_hash);
    return it != per_mod_count_.end() ? it->second : 0u;
}

} // namespace modsdk
