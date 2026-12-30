// Portable 5-language localization (English, Russian, Hungarian, Spanish, Simplified Chinese)
// and privacy IP address masking helpers (BUG-1572, BUG-1575).
#pragma once

#include <cctype>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <unordered_map>

namespace i18n {

enum class Lang : uint8_t {
    En = 0,
    Ru = 1,
    Hu = 2,
    Es = 3,
    Zh = 4,
    Count = 5,
};

inline Lang g_lang = Lang::En;
inline bool g_lang_auto = true;

inline Lang lang() { return g_lang; }
inline bool is_auto() { return g_lang_auto; }
inline bool is_ru() { return g_lang == Lang::Ru; }

inline void set_lang(Lang l, bool is_auto_mode = false)
{
    g_lang = (uint8_t)l < (uint8_t)Lang::Count ? l : Lang::En;
    g_lang_auto = is_auto_mode;
}

inline const char* lang_code(Lang l)
{
    switch (l) {
    case Lang::En: return "en";
    case Lang::Ru: return "ru";
    case Lang::Hu: return "hu";
    case Lang::Es: return "es";
    case Lang::Zh: return "zh";
    default: return "en";
    }
}

inline const char* lang_display(Lang l)
{
    switch (l) {
    case Lang::En: return "English";
    case Lang::Ru: return "Русский";
    case Lang::Hu: return "Magyar";
    case Lang::Es: return "Español";
    case Lang::Zh: return "中文";
    default: return "English";
    }
}

// Windows PRIMARYLANGID mapping without including <windows.h>
inline Lang lang_from_win_primary(uint16_t primary_id)
{
    switch (primary_id) {
    case 0x19: return Lang::Ru; // LANG_RUSSIAN
    case 0x0E: return Lang::Hu; // LANG_HUNGARIAN
    case 0x0A: return Lang::Es; // LANG_SPANISH
    case 0x04: return Lang::Zh; // LANG_CHINESE
    default: return Lang::En;
    }
}

inline bool parse_lang(const std::string& raw, Lang& out, bool& out_auto)
{
    std::string s;
    s.reserve(raw.size());
    for (unsigned char c : raw)
        if (!std::isspace(c))
            s.push_back((char)std::tolower(c));
    out_auto = false;
    if (s.empty() || s == "auto") {
        out_auto = true;
        out = Lang::En;
        return true;
    }
    if (s == "en" || s == "english") {
        out = Lang::En;
        return true;
    }
    if (s == "ru" || s == "russian") {
        out = Lang::Ru;
        return true;
    }
    if (s == "hu" || s == "hungarian" || s == "magyar") {
        out = Lang::Hu;
        return true;
    }
    if (s == "es" || s == "spanish" || s == "espanol") {
        out = Lang::Es;
        return true;
    }
    if (s == "zh" || s == "zh-cn" || s == "zh_cn" || s == "zh-tw" || s == "chinese" || s == "cn") {
        out = Lang::Zh;
        return true;
    }
    return false;
}

// BUG-1572: Mask IP/hostname while keeping port visible (e.g. "192.168.1.5:47810" -> "***.***.***.***:47810").
// Handles comma-separated host address lists ("192.168.1.5:47810,  10.0.0.2:47810" -> "***.***.***.***:47810").
inline std::string mask_ip_address(const std::string& raw)
{
    if (raw.empty())
        return {};
    // Take first entry if comma-separated so multiple local interfaces collapse to one clean mask
    size_t comma = raw.find(',');
    std::string first = comma == std::string::npos ? raw : raw.substr(0, comma);
    while (!first.empty() && std::isspace((unsigned char)first.front()))
        first.erase(first.begin());
    while (!first.empty() && std::isspace((unsigned char)first.back()))
        first.pop_back();
    if (first.empty())
        return {};
    // Preserve ":port" suffix if present (handles IPv4:port, hostname:port, [IPv6]:port)
    std::string port;
    size_t colon = first.rfind(':');
    size_t rbr = first.rfind(']');
    if (colon != std::string::npos && (rbr == std::string::npos || colon > rbr)) {
        std::string cand = first.substr(colon + 1);
        bool all_digits = !cand.empty();
        for (unsigned char c : cand)
            if (!std::isdigit(c))
                all_digits = false;
        if (all_digits)
            port = ":" + cand;
    }
    return std::string("***.***.***.***") + port;
}

// BUG-1760 / NET-31: Redact raw IP addresses and typed hostnames from error/status lines when streamer mode (Hide IP) is active.
inline std::string redact_ip_error(const std::string& msg, const std::string& raw_addr = {})
{
    if (msg.empty())
        return {};
    std::string out = msg;
    auto is_word = [](unsigned char c) {
        return std::isalnum(c) || c == '-' || c == '_';
    };
    auto replace_all = [](std::string& s, const std::string& from, const std::string& to) {
        if (from.empty())
            return;
        for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos; pos += to.size())
            s.replace(pos, from.size(), to);
    };
    auto replace_bounded = [&](std::string& s, const std::string& from, const std::string& to) {
        if (from.empty())
            return;
        for (size_t pos = 0; (pos = s.find(from, pos)) != std::string::npos;) {
            size_t end = pos + from.size();
            bool ok_l = (pos == 0) || !is_word((unsigned char)s[pos - 1]);
            bool ok_r = (end == s.size()) || !is_word((unsigned char)s[end]);
            if (ok_l && ok_r) {
                s.replace(pos, from.size(), to);
                pos += to.size();
            } else {
                pos += 1;
            }
        }
    };
    auto redact_token = [&](const std::string& tok) {
        if (tok.empty())
            return;
        bool has_sep = (tok.find(':') != std::string::npos || tok.find('.') != std::string::npos);
        if (has_sep && tok.size() >= 3)
            replace_all(out, tok, mask_ip_address(tok));
        else if (!has_sep && tok.size() >= 3)
            replace_bounded(out, tok, mask_ip_address(tok));

        std::string host = tok;
        size_t colon = host.rfind(':');
        size_t rbr = host.rfind(']');
        if (colon != std::string::npos && (rbr == std::string::npos || colon > rbr)) {
            std::string port_s = host.substr(colon + 1);
            bool all_digits = !port_s.empty();
            for (unsigned char c : port_s)
                if (!std::isdigit(c))
                    all_digits = false;
            if (all_digits)
                host.resize(colon);
        }
        if (host.size() >= 2 && host.front() == '[' && host.back() == ']')
            host = host.substr(1, host.size() - 2);
        if (host.size() < 3)
            return;
        bool host_has_sep = (host.find(':') != std::string::npos || host.find('.') != std::string::npos);
        if (host_has_sep)
            replace_all(out, host, "***.***.***.***");
        else
            replace_bounded(out, host, "***.***.***.***");
    };

    if (!raw_addr.empty()) {
        // Parse comma/semicolon-separated address entries and strip leading "Label: " prefixes (BUG-0236).
        size_t pos = 0;
        while (pos < raw_addr.size()) {
            size_t sep = raw_addr.find_first_of(",;", pos);
            std::string part = (sep == std::string::npos) ? raw_addr.substr(pos) : raw_addr.substr(pos, sep - pos);
            pos = (sep == std::string::npos) ? raw_addr.size() : sep + 1;
            while (!part.empty() && std::isspace((unsigned char)part.front()))
                part.erase(part.begin());
            while (!part.empty() && std::isspace((unsigned char)part.back()))
                part.pop_back();
            if (part.empty())
                continue;
            // If the entry has whitespace (e.g. "Friends connect to: host:47810"), strip any leading "Label: "
            // prefix and inspect address-shaped words so label text like "Friends" is never redacted.
            size_t label_end = part.rfind(": ");
            if (label_end != std::string::npos && label_end + 2 < part.size()) {
                part = part.substr(label_end + 2);
                while (!part.empty() && std::isspace((unsigned char)part.front()))
                    part.erase(part.begin());
            }
            bool has_space = false;
            for (unsigned char c : part)
                if (std::isspace(c)) {
                    has_space = true;
                    break;
                }
            if (!has_space) {
                redact_token(part);
            } else {
                size_t wpos = 0;
                bool first_word = true;
                while (wpos < part.size()) {
                    while (wpos < part.size() && std::isspace((unsigned char)part[wpos]))
                        wpos++;
                    size_t wend = wpos;
                    while (wend < part.size() && !std::isspace((unsigned char)part[wend]))
                        wend++;
                    if (wend > wpos) {
                        std::string w = part.substr(wpos, wend - wpos);
                        bool addr_like = (w.find('.') != std::string::npos) ||
                                         (w.find(':') != std::string::npos && w.back() != ':');
                        if (addr_like || (first_word && label_end != std::string::npos))
                            redact_token(w);
                        first_word = false;
                    }
                    wpos = wend;
                }
            }
        }
    }
    // Redact localized "cannot resolve <host>" in all 5 supported languages regardless of whether raw_addr was passed
    static constexpr const char* kResolvePrefixes[] = {
        "cannot resolve ",
        "не удалось найти адрес ",
        "nem oldható fel: ",
        "no se puede resolver ",
        "无法解析地址 ",
    };
    for (const char* cpfx : kResolvePrefixes) {
        const std::string pfx(cpfx);
        for (size_t pos = 0; (pos = out.find(pfx, pos)) != std::string::npos;) {
            size_t start = pos + pfx.size();
            size_t end = start;
            while (end < out.size() && !std::isspace((unsigned char)out[end]) && out[end] != ')' &&
                   out[end] != '(' && out[end] != ',')
                end++;
            if (end > start) {
                out.replace(start, end - start, "***.***.***.***");
                pos = start + 15;
            } else {
                pos = start;
            }
        }
    }
    // Redact any literal IPv4 dotted-quad (preserving an optional :port suffix)
    for (size_t i = 0; i < out.size();) {
        if (!std::isdigit((unsigned char)out[i]) || (i > 0 && (std::isalnum((unsigned char)out[i - 1]) || out[i - 1] == '.'))) {
            i++;
            continue;
        }
        size_t p = i;
        int octets = 0;
        bool ok = true;
        while (octets < 4) {
            size_t d0 = p;
            int val = 0;
            while (p < out.size() && std::isdigit((unsigned char)out[p]) && p - d0 < 3)
                val = val * 10 + (out[p++] - '0');
            if (p == d0 || val > 255) {
                ok = false;
                break;
            }
            octets++;
            if (octets < 4) {
                if (p >= out.size() || out[p] != '.') {
                    ok = false;
                    break;
                }
                p++;
            }
        }
        if (ok && (p == out.size() || (!std::isalnum((unsigned char)out[p]) && out[p] != '.'))) {
            out.replace(i, p - i, "***.***.***.***");
            i += 15;
        } else {
            i++;
        }
    }
    return out;
}

struct Entry {
    const char* en;
    const char* ru;
    const char* hu;
    const char* es;
    const char* zh;
};

// Core UI, settings, Rivals, Space, and gameplay toast dictionary.
// Keyed by exact English source string.
struct SettingTr {
    const char* key;
    const char* label[4]; // Ru, Hu, Es, Zh
    const char* help[4];  // Ru, Hu, Es, Zh
};

// Translation tables live in a single translation unit (i18n.cpp) to avoid duplicating
// ~17 MiB of .rdata string literal pools across every .cpp that includes i18n.h.
std::span<const Entry> strings();
std::span<const SettingTr> settings();
const std::unordered_map<std::string_view, const Entry*>& string_map();
const std::unordered_map<std::string_view, const SettingTr*>& setting_map();
const char* setting_help_en(const char* key);
std::string format_party_difficulty_help(Lang l);

inline const char* tr_lang(Lang l, const char* en, const char* ru = nullptr)
{
    if (!en)
        return "";
    if (l == Lang::En)
        return en;
    const auto& m = string_map();
    auto it = m.find(en);
    if (it != m.end()) {
        const Entry* e = it->second;
        switch (l) {
        case Lang::Ru: return (e->ru && *e->ru) ? e->ru : (ru && *ru ? ru : en);
        case Lang::Hu: return (e->hu && *e->hu) ? e->hu : en;
        case Lang::Es: return (e->es && *e->es) ? e->es : en;
        case Lang::Zh: return (e->zh && *e->zh) ? e->zh : en;
        default: return en;
        }
    }
    if (l == Lang::Ru && ru && *ru)
        return ru;
    return en;
}

inline const char* tr(const char* en, const char* ru = nullptr)
{
    return tr_lang(g_lang, en, ru);
}

inline const char* setting_label(const char* key, const char* fallback_en, Lang l = g_lang)
{
    if (l == Lang::En || !key)
        return fallback_en ? fallback_en : "";
    auto it = setting_map().find(key);
    if (it != setting_map().end()) {
        const char* s = it->second->label[(uint8_t)l - 1];
        if (s && *s)
            return s;
    }
    return fallback_en ? fallback_en : "";
}

inline const char* setting_help(const char* key, const char* fallback_en, Lang l = g_lang)
{
    if (!key)
        return fallback_en ? fallback_en : "";
    if (l == Lang::En) {
        if (const char* ov = setting_help_en(key))
            return ov;
        return fallback_en ? fallback_en : "";
    }
    auto it = setting_map().find(key);
    if (it != setting_map().end()) {
        const char* s = it->second->help[(uint8_t)l - 1];
        if (s && *s)
            return s;
    }
    return fallback_en ? fallback_en : "";
}

inline const char* setting_group(const char* group_en, Lang l = g_lang)
{
    return tr_lang(l, group_en);
}

inline std::string setting_value(const std::string& val_en, Lang l = g_lang)
{
    if (l == Lang::En)
        return val_en == "on" ? "On" : val_en == "off" ? "Off" : val_en == "own" ? "Own" : val_en == "host" ? "Host's" : val_en;
    if (val_en == "on") return tr_lang(l, "On");
    if (val_en == "off") return tr_lang(l, "Off");
    if (val_en == "own") return tr_lang(l, "Own");
    if (val_en == "host") return tr_lang(l, "Host's");
    return tr_lang(l, val_en.c_str());
}

inline const char* peer_silence_text(bool loading)
{
    if (loading)
        return tr(" was loading at the last update");
    return tr(" is not responding (game minimized or frozen?)");
}

// Keep the exact F9 button caption visible even if a long title or player name is clipped.
inline std::string adventure_invite_text(bool active, bool can_join, const std::string& player, const std::string& title)
{
    if (!active)
        return std::string(tr("Adventure")) + " - " + player;
    std::string action = can_join ? std::string("F9 -> ") + tr("Join Adventure") : tr("Quick Play");
    return action + " - " + title + " - " + player;
}

// BUG-2020: Russian plural agreement (0 = 1/21/31..., 1 = 2-4/22-24..., 2 = 0/5-20/25-30...)
// and localized parts unlock phrases + singular/plural editor suffix.
inline int ru_plural_form(size_t n)
{
    size_t mod100 = n % 100;
    size_t mod10 = n % 10;
    if (mod10 == 1 && mod100 != 11)
        return 0;
    if (mod10 >= 2 && mod10 <= 4 && (mod100 < 12 || mod100 > 14))
        return 1;
    return 2;
}

inline std::string parts_count_text(size_t n, bool cell, Lang l = g_lang)
{
    if (n == 1)
        return tr_lang(l, cell ? "a new cell part" : "a new creature part");
    if (l == Lang::Ru) {
        int form = ru_plural_form(n);
        if (cell)
            return std::to_string(n) +
                   (form == 0 ? " новую часть клетки"
                    : form == 1 ? " новые части клетки"
                                : " новых частей клетки");
        return std::to_string(n) +
               (form == 0 ? " новую часть существа"
                : form == 1 ? " новые части существа"
                            : " новых частей существа");
    }
    return std::to_string(n) + tr_lang(l, cell ? " new cell parts" : " new creature parts");
}

inline const char* parts_in_editor_suffix(size_t n, Lang l = g_lang)
{
    return tr_lang(l, n == 1 ? ": it is in your editor too" : ": they are in your editor too");
}

} // namespace i18n
