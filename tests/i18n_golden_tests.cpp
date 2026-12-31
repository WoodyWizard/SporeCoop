// Phase 0 i18n & localization equivalence golden tests.
// Standalone single-TU UNIT_CPP_SIMPLE host binary:
//   g++ -std=c++20 -O1 -g -Wall -Werror -fsanitize=address,undefined -Imods/coop tests/i18n_golden_tests.cpp
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

#include "i18n.h"
#include "net/utf8.h"
#include "notify_text.h"
#define PARTY_DIFFICULTY_PURE_HELPERS_ONLY
#include "party_difficulty.h"
#undef PARTY_DIFFICULTY_PURE_HELPERS_ONLY
#include "adventure_logic.h"
#include "settings_core.h"
#include "tooltip_wrap.h"

static int g_fail = 0;

#define CHECK(cond)                                                     \
    do {                                                                \
        if (!(cond)) {                                                  \
            std::printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            g_fail++;                                                   \
        }                                                               \
    } while (0)

namespace {

constexpr i18n::Lang kAllLangs[5] = {
    i18n::Lang::En,
    i18n::Lang::Ru,
    i18n::Lang::Hu,
    i18n::Lang::Es,
    i18n::Lang::Zh,
};

constexpr uint64_t kFnvOffsetBasis = 0xCBF29CE484222325ULL;
constexpr uint64_t kFnvPrime = 0x100000001B3ULL;

uint64_t fnv1a_feed_string(uint64_t h, std::string_view sv)
{
    for (unsigned char c : sv) {
        h ^= (uint64_t)c;
        h *= kFnvPrime;
    }
    // Mix NUL separator so adjacent string boundaries cannot collide.
    h ^= 0ULL;
    h *= kFnvPrime;
    return h;
}

struct PrintfTokens {
    std::vector<std::string> specs;
    std::vector<std::string> all_pct;
};

bool is_printf_conversion(char c)
{
    switch (c) {
    case 'd':
    case 'i':
    case 'u':
    case 'o':
    case 'x':
    case 'X':
    case 'f':
    case 'F':
    case 'e':
    case 'E':
    case 'g':
    case 'G':
    case 'a':
    case 'A':
    case 'c':
    case 's':
    case 'p':
    case 'n':
        return true;
    default:
        return false;
    }
}

// Parse standard printf format specifiers (excluding the space flag so plain text like
// "50% damage" or "50% faster" is not mistaken for "% d" / "% f").
PrintfTokens extract_printf_tokens(std::string_view sv)
{
    PrintfTokens out;
    size_t i = 0;
    const size_t n = sv.size();
    while (i < n) {
        if (sv[i] != '%') {
            i++;
            continue;
        }
        if (i + 1 < n && sv[i + 1] == '%') {
            out.all_pct.emplace_back("%%");
            i += 2;
            continue;
        }
        size_t j = i + 1;
        // Flags: '-', '+', '#', '0'
        while (j < n && (sv[j] == '-' || sv[j] == '+' || sv[j] == '#' || sv[j] == '0'))
            j++;
        // Optional width
        if (j < n && sv[j] == '*') {
            j++;
        } else {
            while (j < n && std::isdigit((unsigned char)sv[j]))
                j++;
        }
        // Optional precision
        if (j < n && sv[j] == '.') {
            j++;
            if (j < n && sv[j] == '*') {
                j++;
            } else {
                while (j < n && std::isdigit((unsigned char)sv[j]))
                    j++;
            }
        }
        // Optional length modifier (hh, h, ll, l, z, t, j)
        if (j < n) {
            if ((sv[j] == 'h' || sv[j] == 'l') && j + 1 < n && sv[j + 1] == sv[j])
                j += 2;
            else if (sv[j] == 'h' || sv[j] == 'l' || sv[j] == 'z' || sv[j] == 't' || sv[j] == 'j')
                j++;
        }
        if (j < n && is_printf_conversion(sv[j])) {
            std::string tok(sv.substr(i, j - i + 1));
            out.specs.push_back(tok);
            out.all_pct.push_back(tok);
            i = j + 1;
        } else {
            out.all_pct.emplace_back("STRAY%");
            i++;
        }
    }
    return out;
}

std::string repeat_str(const char* s, size_t count)
{
    std::string out;
    out.reserve(std::strlen(s) * count);
    for (size_t i = 0; i < count; i++)
        out += s;
    return out;
}

// -----------------------------------------------------------------------------
// 1. Self-test of the printf format specifier extractor + full kStrings[] audit
// -----------------------------------------------------------------------------
void test_printf_extractor_selftest()
{
    std::printf("printf format extractor self-test\n");
    {
        auto t = extract_printf_tokens("Player %s: %d/%u hp=%.1f id=%08X (100%%)");
        std::vector<std::string> want_specs = {"%s", "%d", "%u", "%.1f", "%08X"};
        std::vector<std::string> want_all = {"%s", "%d", "%u", "%.1f", "%08X", "%%"};
        CHECK(t.specs == want_specs);
        CHECK(t.all_pct == want_all);
    }
    {
        // Plain prose percentages must not produce bogus printf specifiers.
        auto t = extract_printf_tokens("pincer attack: +50% damage, 50% faster, >50% of cities");
        CHECK(t.specs.empty());
    }
    {
        // Mismatched or reordered specifiers must be detected.
        auto a = extract_printf_tokens("%s earned %.1f (%08X)");
        auto b = extract_printf_tokens("%s earned %d (%08X)");
        auto c = extract_printf_tokens("%.1f earned %s (%08X)");
        CHECK(a.specs != b.specs);
        CHECK(a.specs != c.specs);
    }
    {
        // Stray unescaped % inside a format string must be detected in all_pct.
        auto ok = extract_printf_tokens("Impressing: %d%%");
        auto bad = extract_printf_tokens("Impressing: %d%");
        CHECK(ok.specs == bad.specs);
        CHECK(ok.all_pct != bad.all_pct);
    }
}

void test_kstrings_all_5_langs_and_format_parity()
{
    std::printf("kStrings[] 5-language completeness, UTF-8, U+2014 ban & printf parity\n");
    std::unordered_set<std::string> seen_en;
    size_t entry_count = 0;
    size_t fmt_count = 0;

    for (const auto& e : i18n::strings()) {
        entry_count++;
        const char* cols[5] = {e.en, e.ru, e.hu, e.es, e.zh};
        CHECK(e.en != nullptr && *e.en != '\0');
        if (!e.en || !*e.en)
            continue;

        bool inserted = seen_en.insert(e.en).second;
        if (!inserted)
            std::printf("  duplicate kStrings key: '%s'\n", e.en);
        CHECK(inserted);

        for (int li = 0; li < 5; li++) {
            const char* col = cols[li];
            CHECK(col != nullptr && *col != '\0');
            if (!col)
                continue;
            std::string sv(col);
            CHECK(utf8::valid(sv));
            CHECK(sv.find("\xE2\x80\x94") == std::string::npos); // zero U+2014 em dashes

            // Verify runtime tr_lang returns exact table entry and ignores 2nd-arg fallback.
            const char* got = i18n::tr_lang(kAllLangs[li], e.en);
            CHECK(std::strcmp(got, col) == 0);
            const char* got_fb = i18n::tr_lang(kAllLangs[li], e.en, "__FALLBACK_MUST_NOT_WIN__");
            CHECK(std::strcmp(got_fb, col) == 0);
        }

        // Printf format specifier parity across all 5 languages.
        PrintfTokens en_tok = extract_printf_tokens(e.en);
        if (!en_tok.specs.empty())
            fmt_count++;
        for (int li = 1; li < 5; li++) {
            if (!cols[li])
                continue;
            PrintfTokens tr_tok = extract_printf_tokens(cols[li]);
            if (tr_tok.specs != en_tok.specs) {
                std::printf("  printf spec mismatch [%s] key='%s' val='%s'\n",
                            i18n::lang_code(kAllLangs[li]), e.en, cols[li]);
            }
            CHECK(tr_tok.specs == en_tok.specs);
            if (!en_tok.specs.empty()) {
                if (tr_tok.all_pct != en_tok.all_pct) {
                    std::printf("  printf %% escape mismatch [%s] key='%s' val='%s'\n",
                                i18n::lang_code(kAllLangs[li]), e.en, cols[li]);
                }
                CHECK(tr_tok.all_pct == en_tok.all_pct);
            }
        }
    }

    CHECK(entry_count > 1000);
    CHECK(fmt_count > 150);

    // Also verify kSettingsTr[] integrity across all 4 non-English columns.
    std::unordered_set<std::string> seen_settings;
    for (const auto& st : i18n::settings()) {
        CHECK(st.key != nullptr && *st.key != '\0');
        CHECK(seen_settings.insert(st.key).second);
        for (int i = 0; i < 4; i++) {
            CHECK(st.label[i] != nullptr && *st.label[i] != '\0');
            CHECK(st.help[i] != nullptr && *st.help[i] != '\0');
            if (st.label[i]) {
                std::string lbl(st.label[i]);
                CHECK(utf8::valid(lbl));
                CHECK(lbl.find("\xE2\x80\x94") == std::string::npos);
            }
            if (st.help[i]) {
                std::string hlp(st.help[i]);
                CHECK(utf8::valid(hlp));
                CHECK(hlp.find("\xE2\x80\x94") == std::string::npos);
            }
        }
        for (int li = 1; li < 5; li++) {
            const char* lbl = i18n::setting_label(st.key, "__EN_FALLBACK__", kAllLangs[li]);
            const char* hlp = i18n::setting_help(st.key, "__EN_FALLBACK__", kAllLangs[li]);
            CHECK(std::strcmp(lbl, st.label[li - 1]) == 0);
            CHECK(std::strcmp(hlp, st.help[li - 1]) == 0);
        }
    }
    std::printf("  verified %zu kStrings entries (%zu printf format entries) and %zu kSettingsTr entries\n",
                entry_count, fmt_count, seen_settings.size());
}

// -----------------------------------------------------------------------------
// 2. Deterministic FNV-1a 64-bit golden hashes over core UI & gameplay strings
// -----------------------------------------------------------------------------
void test_core_golden_fnv1a_hashes()
{
    std::printf("core UI/gameplay 64-bit FNV-1a golden hashes (5 languages)\n");
    static constexpr const char* kCoreKeys[] = {
        // Main menu, lobby & buttons
        "Co-op",
        "CO-OP",
        "CO-OP LOBBY",
        "CO-OP: SETTINGS",
        "CO-OP: SPACE",
        "CO-OP: RIVALS",
        "Host a game",
        "Join a game",
        "Settings",
        "Settings (%d)",
        "Settings (%d changed)",
        "I'm ready",
        "Not ready",
        "Evolve now",
        "Start now",
        "Send my world",
        "Close session",
        "Leave",
        "Report a problem",
        "Continue",
        "< Back",
        "< Lobby",
        // Stages & settings labels
        "All stages",
        "Cell",
        "Creature",
        "Tribe",
        "Civilization",
        "Space",
        "Adventure",
        "Session settings",
        "Language",
        "Hide IP (streamer mode)",
        "On",
        "Off",
        "Own",
        "Host's",
        // Rivals & diplomacy
        "Together",
        "Rivals",
        "Neutral",
        "War",
        "Ally",
        "%s declared war on %s!",
        "%s and %s are now allies",
        "%s proposed an alliance to you (F9 -> Rivals)",
        // Core gameplay & format strings
        "Autosave completed",
        "+%d DNA from %s's hunt",
        "Impressing: %d%%",
        "Receiving %s's world: %u%%",
        "%s earned %.0f food (shared)",
        "Pack: %s  |  rescue %s  |  joint hits %u, rescues %u  |  hits host %u, partners %u",
        "Game is running out of memory (32-bit): save and restart soon",
        "SporeCoop %s is available: open Co-op and press Update",
        "%s plays SporeCoop %s; you have SporeCoop %s: some things may not match",
        // Space & networking
        "Connected to host",
        "Disconnected: ",
        "Cannot join: ",
        "cannot resolve ",
        "Your galaxy together",
        "Jump there",
        "Fly there",
        "Dropped spice is local: use the Co-op menu (F9 -> Space) to gift spice to partners",
    };

    static constexpr uint64_t kExpectedLangHash[5] = {
        0x6E0507E595B6C9B7ULL, // En
        0x63AE1F6C1BCC6F57ULL, // Ru (BUG-2262: Pack rescue -> защита)
        0xB57067B1BCD2442AULL, // Hu
        0x92783ADDDE80ABFEULL, // Es
        0xF159AF15578DB9BBULL, // Zh
    };
    static constexpr uint64_t kExpectedCombinedHash = 0x59D1054B0002D8F7ULL;

    uint64_t combined = kFnvOffsetBasis;
    for (int li = 0; li < 5; li++) {
        uint64_t h = kFnvOffsetBasis;
        for (const char* key : kCoreKeys) {
            CHECK(i18n::string_map().count(key) == 1);
            const char* tr = i18n::tr_lang(kAllLangs[li], key);
            CHECK(tr != nullptr && *tr != '\0');
            CHECK(utf8::valid(tr));
            h = fnv1a_feed_string(h, tr);
            combined = fnv1a_feed_string(combined, tr);
        }
        if (h != kExpectedLangHash[li]) {
            std::printf("  golden hash mismatch [%s]: got 0x%016llX, expected 0x%016llX\n",
                        i18n::lang_code(kAllLangs[li]), (unsigned long long)h,
                        (unsigned long long)kExpectedLangHash[li]);
        }
        CHECK(h == kExpectedLangHash[li]);
    }
    if (combined != kExpectedCombinedHash) {
        std::printf("  combined golden hash mismatch: got 0x%016llX, expected 0x%016llX\n",
                    (unsigned long long)combined, (unsigned long long)kExpectedCombinedHash);
    }
    CHECK(combined == kExpectedCombinedHash);
}

// -----------------------------------------------------------------------------
// 3. i18n::tr(en, ru) 2-arg fallback vs kStrings[] precedence & language API
// -----------------------------------------------------------------------------
void test_tr_precedence_and_lang_api()
{
    std::printf("i18n::tr 2-arg fallback vs kStrings[] precedence & Lang helpers\n");

    // 3a. Precedence: kStrings[] MUST override the 2nd arg for all languages.
    // Note: " (autosave on)" has kStrings ru " (автосохр. вкл.)" (BUG-2262 W3-50) while old callsites passed " (автосохранение)".
    struct PrecedenceCase {
        const char* en;
        const char* alt_ru;
        const char* want_ru;
        const char* want_hu;
        const char* want_es;
        const char* want_zh;
    };
    const PrecedenceCase kPrec[] = {
        {"Host a game", "НЕВЕРНЫЙ_ПЕРЕВОД", "Создать игру", "Játék létrehozása", "Crear partida", "创建房间"},
        {" (autosave on)", " (автосохранение)", " (автосохр. вкл.)", " (auto mentés)", " (autoguard.)", " (自动保存)"},
        {"Autosave completed", "Другой текст", "Автосохранение выполнено", "Automatikus mentés kész",
         "Autoguardado completado", "自动保存完成"},
    };
    for (const auto& tc : kPrec) {
        i18n::set_lang(i18n::Lang::En);
        CHECK(std::strcmp(i18n::tr(tc.en, tc.alt_ru), tc.en) == 0);
        i18n::set_lang(i18n::Lang::Ru);
        CHECK(std::strcmp(i18n::tr(tc.en, tc.alt_ru), tc.want_ru) == 0);
        CHECK(std::strcmp(i18n::tr(tc.en), tc.want_ru) == 0);
        i18n::set_lang(i18n::Lang::Hu);
        CHECK(std::strcmp(i18n::tr(tc.en, tc.alt_ru), tc.want_hu) == 0);
        i18n::set_lang(i18n::Lang::Es);
        CHECK(std::strcmp(i18n::tr(tc.en, tc.alt_ru), tc.want_es) == 0);
        i18n::set_lang(i18n::Lang::Zh);
        CHECK(std::strcmp(i18n::tr(tc.en, tc.alt_ru), tc.want_zh) == 0);
    }

    // 3b. Fallback: key NOT in kStrings[] uses 2nd arg ONLY in Lang::Ru when non-empty.
    const char* unknown_en = "__phase0_unknown_key_not_in_kStrings__";
    const char* unknown_ru = "__запасной_русский_перевод__";
    CHECK(i18n::string_map().count(unknown_en) == 0);

    i18n::set_lang(i18n::Lang::En);
    CHECK(std::strcmp(i18n::tr(unknown_en, unknown_ru), unknown_en) == 0);
    CHECK(std::strcmp(i18n::tr(unknown_en), unknown_en) == 0);

    i18n::set_lang(i18n::Lang::Ru);
    CHECK(std::strcmp(i18n::tr(unknown_en, unknown_ru), unknown_ru) == 0);
    CHECK(std::strcmp(i18n::tr(unknown_en, nullptr), unknown_en) == 0);
    CHECK(std::strcmp(i18n::tr(unknown_en, ""), unknown_en) == 0);

    for (i18n::Lang l : {i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh}) {
        i18n::set_lang(l);
        CHECK(std::strcmp(i18n::tr(unknown_en, unknown_ru), unknown_en) == 0);
        CHECK(std::strcmp(i18n::tr(unknown_en), unknown_en) == 0);
    }

    // 3c. Null-pointer safety
    for (i18n::Lang l : kAllLangs) {
        CHECK(std::strcmp(i18n::tr_lang(l, nullptr), "") == 0);
        CHECK(std::strcmp(i18n::tr_lang(l, nullptr, "fallback"), "") == 0);
    }

    // 3d. Lang state, parsing, Windows PRIMARYLANGID mapping, and helpers
    i18n::set_lang(i18n::Lang::Ru, false);
    CHECK(i18n::lang() == i18n::Lang::Ru && i18n::is_ru() && !i18n::is_auto());
    i18n::set_lang(static_cast<i18n::Lang>(99), true);
    CHECK(i18n::lang() == i18n::Lang::En && !i18n::is_ru() && i18n::is_auto());

    CHECK(std::strcmp(i18n::lang_code(i18n::Lang::En), "en") == 0);
    CHECK(std::strcmp(i18n::lang_code(i18n::Lang::Ru), "ru") == 0);
    CHECK(std::strcmp(i18n::lang_code(i18n::Lang::Hu), "hu") == 0);
    CHECK(std::strcmp(i18n::lang_code(i18n::Lang::Es), "es") == 0);
    CHECK(std::strcmp(i18n::lang_code(i18n::Lang::Zh), "zh") == 0);

    CHECK(std::strcmp(i18n::lang_display(i18n::Lang::En), "English") == 0);
    CHECK(std::strcmp(i18n::lang_display(i18n::Lang::Ru), "Русский") == 0);
    CHECK(std::strcmp(i18n::lang_display(i18n::Lang::Hu), "Magyar") == 0);
    CHECK(std::strcmp(i18n::lang_display(i18n::Lang::Es), "Español") == 0);
    CHECK(std::strcmp(i18n::lang_display(i18n::Lang::Zh), "中文") == 0);

    CHECK(i18n::lang_from_win_primary(0x19) == i18n::Lang::Ru);
    CHECK(i18n::lang_from_win_primary(0x0E) == i18n::Lang::Hu);
    CHECK(i18n::lang_from_win_primary(0x0A) == i18n::Lang::Es);
    CHECK(i18n::lang_from_win_primary(0x04) == i18n::Lang::Zh);
    CHECK(i18n::lang_from_win_primary(0x09) == i18n::Lang::En);

    i18n::Lang parsed = i18n::Lang::En;
    bool parsed_auto = false;
    CHECK(i18n::parse_lang("  AUTO ", parsed, parsed_auto) && parsed_auto && parsed == i18n::Lang::En);
    CHECK(i18n::parse_lang("", parsed, parsed_auto) && parsed_auto && parsed == i18n::Lang::En);
    CHECK(i18n::parse_lang("Ru", parsed, parsed_auto) && !parsed_auto && parsed == i18n::Lang::Ru);
    CHECK(i18n::parse_lang("magyar", parsed, parsed_auto) && !parsed_auto && parsed == i18n::Lang::Hu);
    CHECK(i18n::parse_lang("Espanol", parsed, parsed_auto) && !parsed_auto && parsed == i18n::Lang::Es);
    CHECK(i18n::parse_lang("zh-CN", parsed, parsed_auto) && !parsed_auto && parsed == i18n::Lang::Zh);
    CHECK(!i18n::parse_lang("fr", parsed, parsed_auto));

    CHECK(i18n::setting_value("on", i18n::Lang::En) == "On");
    CHECK(i18n::setting_value("off", i18n::Lang::Ru) == "Выкл");
    CHECK(i18n::setting_value("own", i18n::Lang::Hu) == "Saját");
    CHECK(i18n::setting_value("host", i18n::Lang::Es) == "Anfitrión");
    CHECK(i18n::setting_value("15 min", i18n::Lang::Zh) == "15 分钟");

    // Russian plural form rules (0: 1/21, 1: 2-4/22-24, 2: 0/5-20/25)
    CHECK(i18n::ru_plural_form(0) == 2);
    CHECK(i18n::ru_plural_form(1) == 0);
    CHECK(i18n::ru_plural_form(2) == 1);
    CHECK(i18n::ru_plural_form(4) == 1);
    CHECK(i18n::ru_plural_form(5) == 2);
    CHECK(i18n::ru_plural_form(11) == 2);
    CHECK(i18n::ru_plural_form(14) == 2);
    CHECK(i18n::ru_plural_form(21) == 0);
    CHECK(i18n::ru_plural_form(22) == 1);
    CHECK(i18n::ru_plural_form(111) == 2);
    CHECK(i18n::parts_count_text(1, true, i18n::Lang::En) == "a new cell part");
    CHECK(i18n::parts_count_text(3, false, i18n::Lang::En) == "3 new creature parts");
    CHECK(i18n::parts_count_text(2, true, i18n::Lang::Ru) == "2 новые части клетки");
    CHECK(std::strcmp(i18n::parts_in_editor_suffix(1, i18n::Lang::En), ": it is in your editor too") == 0);
    CHECK(std::strcmp(i18n::parts_in_editor_suffix(4, i18n::Lang::En), ": they are in your editor too") == 0);

    // Restore default language state.
    i18n::set_lang(i18n::Lang::En, true);
}

// -----------------------------------------------------------------------------
// 4. Exhaustive i18n::redact_ip_error & i18n::mask_ip_address tests
// -----------------------------------------------------------------------------
void test_redact_ip_error_exhaustive()
{
    std::printf("i18n::redact_ip_error & i18n::mask_ip_address exhaustive tests\n");

    // mask_ip_address
    CHECK(i18n::mask_ip_address("") == "");
    CHECK(i18n::mask_ip_address("   ") == "");
    CHECK(i18n::mask_ip_address("192.168.1.5:47810") == "***.***.***.***:47810");
    CHECK(i18n::mask_ip_address("192.168.1.5") == "***.***.***.***");
    CHECK(i18n::mask_ip_address("192.168.1.5:47810, 10.0.0.2:47810") == "***.***.***.***:47810");
    CHECK(i18n::mask_ip_address("[2001:db8::1]:47810") == "***.***.***.***:47810");
    CHECK(i18n::mask_ip_address("[2001:db8::1]") == "***.***.***.***");
    CHECK(i18n::mask_ip_address("2001:db8::beef") == "***.***.***.***");
    CHECK(i18n::mask_ip_address("play.example.org:56890") == "***.***.***.***:56890");

    // Empty & short safe strings
    CHECK(i18n::redact_ip_error("") == "");
    CHECK(i18n::redact_ip_error("ok") == "ok");
    CHECK(i18n::redact_ip_error("session full") == "session full");
    CHECK(i18n::redact_ip_error("wrong password", "ab") == "wrong password"); // raw_addr < 3 chars ignored
    CHECK(i18n::redact_ip_error("Player 1 joined", "1") == "Player 1 joined");
    CHECK(i18n::redact_ip_error("timeout (30 s)") == "timeout (30 s)");

    // IPv4 literal redaction (with and without raw_addr, ports, multiples, non-IPv4 lookalikes)
    CHECK(i18n::redact_ip_error("Connecting to 192.168.1.42:47810...") ==
          "Connecting to ***.***.***.***:47810...");
    CHECK(i18n::redact_ip_error("Peers 10.0.0.1 and 203.0.113.99:56890 failed") ==
          "Peers ***.***.***.*** and ***.***.***.***:56890 failed");
    CHECK(i18n::redact_ip_error("0.0.0.0 -> 255.255.255.255") ==
          "***.***.***.*** -> ***.***.***.***");
    // Out-of-range octet (>255), 5-octet, and identifier-prefixed strings must NOT be falsely redacted
    CHECK(i18n::redact_ip_error("bad 256.1.1.1 ok") == "bad 256.1.1.1 ok");
    CHECK(i18n::redact_ip_error("ver 1.2.3.4.5 ok") == "ver 1.2.3.4.5 ok");
    CHECK(i18n::redact_ip_error("build v1.2.3.4 ok") == "build v1.2.3.4 ok");

    // IPv6 redaction (bracketed with/without port, bare hex, loopback)
    {
        std::string r = i18n::redact_ip_error("Connecting to [2001:db8::1]:47810...", "[2001:db8::1]:47810");
        CHECK(r == "Connecting to ***.***.***.***:47810...");
        CHECK(r.find("2001") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error("Host 2001:db8::1 unreachable", "[2001:db8::1]:47810");
        CHECK(r == "Host ***.***.***.*** unreachable");
        CHECK(r.find("2001") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error("Failed connecting to [fe80::abcd]", "[fe80::abcd]");
        CHECK(r == "Failed connecting to ***.***.***.***");
        CHECK(r.find("fe80") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error("Failed connecting to 2001:db8::beef", "2001:db8::beef");
        CHECK(r == "Failed connecting to ***.***.***.***");
        CHECK(r.find("beef") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error("Socket [::1]:47810 refused", "[::1]:47810");
        CHECK(r == "Socket ***.***.***.***:47810 refused");
        CHECK(r.find("::1") == std::string::npos);
    }

    // Hostnames (dotted, dotted:port, bare hostname with word-boundary safety)
    {
        std::string r = i18n::redact_ip_error("Connect to secret.home.dyndns.org:56890 failed",
                                              "secret.home.dyndns.org:56890");
        CHECK(r == "Connect to ***.***.***.***:56890 failed");
        CHECK(r.find("secret") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error("Lookup secret.home.dyndns.org timed out",
                                              "secret.home.dyndns.org:56890");
        CHECK(r == "Lookup ***.***.***.*** timed out");
    }
    {
        std::string r = i18n::redact_ip_error("Peer myvpnbox timed out (not xmyvpnboxy)", "myvpnbox:47810");
        CHECK(r == "Peer ***.***.***.*** timed out (not xmyvpnboxy)");
    }

    // Comma and semicolon lists + "Label: addr" prefixes (BUG-0236)
    {
        std::string r = i18n::redact_ip_error(
            "Tried 192.168.1.5:47810, 10.0.0.2:47810 and play.secret.net:47810",
            "192.168.1.5:47810, 10.0.0.2:47810; play.secret.net:47810");
        CHECK(r == "Tried ***.***.***.***:47810, ***.***.***.***:47810 and ***.***.***.***:47810");
        CHECK(r.find("192.168") == std::string::npos);
        CHECK(r.find("10.0.0") == std::string::npos);
        CHECK(r.find("secret") == std::string::npos);
    }
    {
        std::string r = i18n::redact_ip_error(
            "Friends cannot connect to play.secret.net:47810",
            "Friends connect to: play.secret.net:47810");
        CHECK(r == "Friends cannot connect to ***.***.***.***:47810");
        CHECK(r.find("Friends") != std::string::npos);
        CHECK(r.find("secret") == std::string::npos);
    }

    // All 5 localized "cannot resolve" prefixes (without passing raw_addr!)
    struct ResolveCase {
        const char* input;
        const char* expected;
    };
    const ResolveCase kResolveCases[] = {
        {"cannot resolve secret.home.net (timeout)",
         "cannot resolve ***.***.***.*** (timeout)"},
        {"не удалось найти адрес secret.home.net (сервер не отвечает)",
         "не удалось найти адрес ***.***.***.*** (сервер не отвечает)"},
        {"nem oldható fel: secret.home.net, próbáld újra",
         "nem oldható fel: ***.***.***.***, próbáld újra"},
        {"no se puede resolver secret.home.net (sin respuesta)",
         "no se puede resolver ***.***.***.*** (sin respuesta)"},
        {"无法解析地址 secret.home.net (超时)",
         "无法解析地址 ***.***.***.*** (超时)"},
        // IPv6 token right after localized resolve prefix
        {"cannot resolve 2001:db8::cafe",
         "cannot resolve ***.***.***.***"},
    };
    for (const auto& rc : kResolveCases) {
        std::string got = i18n::redact_ip_error(rc.input);
        if (got != rc.expected)
            std::printf("  redact mismatch:\n    in : %s\n    got: %s\n    exp: %s\n", rc.input, got.c_str(), rc.expected);
        CHECK(got == rc.expected);
        CHECK(got.find("secret") == std::string::npos);
        CHECK(got.find("2001:db8") == std::string::npos);
    }
}

// -----------------------------------------------------------------------------
// 5. Exhaustive utf8::* tests (next, valid, clean_text, cut_bytes, head, player_name)
// -----------------------------------------------------------------------------
void test_utf8_exhaustive()
{
    std::printf("utf8::next, valid, clean_text, cut_bytes/head truncation & player_name\n");

    // 5a. Valid multi-script decoding with utf8::next & utf8::valid
    const std::string s_ascii = "SporeCoop_09";
    const std::string s_cyr = "Привет мир";                      // 2-byte Cyrillic + ASCII space
    const std::string s_hu = "Árvíztűrő tükörfúrógép";           // Hungarian diacritics
    const std::string s_es = "¡Español! ¿Ñoño?";                 // Spanish accents
    const std::string s_cjk = "联机合作测试世界";                 // 3-byte CJK
    const std::string s_emoji = "\xF0\x9F\x98\x80\xF4\x8F\xBF\xBF"; // U+1F600 + U+10FFFF
    const std::string s_fffd = "\xEF\xBF\xBD";                   // explicit valid U+FFFD

    for (const std::string& s : {s_ascii, s_cyr, s_hu, s_es, s_cjk, s_emoji, s_fffd}) {
        CHECK(utf8::valid(s));
    }

    // Verify exact code points from utf8::next
    {
        size_t i = 0;
        CHECK(utf8::next(s_cyr, i) == 0x041Fu && i == 2); // 'П'
        CHECK(utf8::next(s_cyr, i) == 0x0440u && i == 4); // 'р'
    }
    {
        size_t i = 0;
        CHECK(utf8::next(s_hu, i) == 0x00C1u && i == 2); // 'Á'
    }
    {
        size_t i = 0;
        CHECK(utf8::next(s_cjk, i) == 0x8054u && i == 3); // '联'
        CHECK(utf8::next(s_cjk, i) == 0x673Au && i == 6); // '机'
    }
    {
        size_t i = 0;
        CHECK(utf8::next(s_emoji, i) == 0x1F600u && i == 4);
        CHECK(utf8::next(s_emoji, i) == 0x10FFFFu && i == 8);
    }

    // 5b. Invalid lead bytes: 0x80..0xBF, 0xC0..0xC1, 0xF5..0xFF (explicitly including 0xF8..0xFF)
    for (unsigned b = 0x80u; b <= 0xFFu; b++) {
        if ((b >= 0xC2u && b <= 0xF4u))
            continue; // valid multi-byte lead byte range
        std::string bad(1, (char)b);
        CHECK(!utf8::valid(bad));
        size_t i = 0;
        uint32_t cp = utf8::next(bad, i);
        CHECK(cp == 0xFFFDu && i == 1);

        // Surrounded by valid ASCII: clean_text strips the invalid byte and keeps surrounding text.
        std::string wrapped = std::string("A") + bad + "B";
        CHECK(!utf8::valid(wrapped));
        std::string cleaned = utf8::clean_text(wrapped, 16);
        CHECK(cleaned == "AB");
        CHECK(utf8::valid(cleaned));
    }

    // Specifically test 0xF8..0xFF followed by continuation bytes (must all be rejected, never OOB)
    for (unsigned b = 0xF8u; b <= 0xFFu; b++) {
        std::string seq;
        seq.push_back((char)b);
        seq.append("\x80\x80\x80\x80");
        CHECK(!utf8::valid(seq));
        size_t i = 0;
        CHECK(utf8::next(seq, i) == 0xFFFDu && i == 1);
        CHECK(utf8::clean_text(std::string("X") + seq + "Y", 32) == "XY");
    }

    // Overlong encodings, UTF-16 surrogates, above U+10FFFF, and truncated multi-byte tails
    const std::string kMalformed[] = {
        std::string("\xC0\xAF", 2),         // overlong '/'
        std::string("\xC1\xBF", 2),         // overlong 0x7F
        std::string("\xE0\x80\xAF", 3),     // overlong 3-byte '/'
        std::string("\xF0\x80\x80\xAF", 4), // overlong 4-byte '/'
        std::string("\xED\xA0\x80", 3),     // U+D800 high surrogate
        std::string("\xED\xBF\xBF", 3),     // U+DFFF low surrogate
        std::string("\xF4\x90\x80\x80", 4), // U+110000 out of Unicode range
        std::string("\xD0", 1),             // truncated 2-byte Cyrillic
        std::string("\xE8\x81", 2),         // truncated 3-byte CJK
        std::string("\xF0\x9F\x98", 3),     // truncated 4-byte emoji
    };
    for (const std::string& bad : kMalformed) {
        CHECK(!utf8::valid(bad));
        size_t i = 0;
        CHECK(utf8::next(bad, i) == 0xFFFDu && i >= 1 && i <= bad.size());
        std::string cleaned = utf8::clean_text(std::string("ok_") + bad + "_end", 32);
        CHECK(cleaned == "ok__end");
        CHECK(utf8::valid(cleaned));
    }

    // 5c. utf8::clean_text control stripping (C0, DEL, C1, U+2028, U+2029) & max_cp enforcement
    {
        std::string dirty;
        dirty.push_back('\x00');
        dirty += "Árvíz\t\r\n";
        dirty.push_back('\x1F');
        dirty.push_back('\x7F');
        dirty += "\xC2\x80\xC2\x9F";         // C1 controls U+0080, U+009F
        dirty += "\xE2\x80\xA8\xE2\x80\xA9"; // Line/Paragraph separators
        dirty += "Привет联机\xF0\x9F\x98\x80";
        std::string clean = utf8::clean_text(dirty, 64);
        CHECK(clean == "ÁrvízПривет联机\xF0\x9F\x98\x80");
        CHECK(utf8::valid(clean));
        CHECK(utf8::count(clean) == 14);

        CHECK(utf8::clean_text(dirty, 0) == "");
        CHECK(utf8::clean_text(dirty, 5) == "Árvíz");
        CHECK(utf8::clean_text(dirty, 11) == "ÁrvízПривет");
        CHECK(utf8::clean_text(dirty, 13) == "ÁrvízПривет联机");
        CHECK(utf8::net_name(repeat_str("联", 40)) == repeat_str("联", utf8::kNameMax));
    }

    // 5d. Mid-codepoint truncation safety: utf8::cut_bytes and utf8::head across all scripts
    const std::string kTruncSamples[] = {s_ascii, s_cyr, s_hu, s_es, s_cjk, s_emoji};
    for (const std::string& s : kTruncSamples) {
        // Test EVERY byte boundary 0..s.size()+2 for cut_bytes
        for (size_t lim = 0; lim <= s.size() + 2; lim++) {
            size_t n = utf8::cut_bytes(s, lim);
            CHECK(n <= lim && n <= s.size());
            std::string sub = s.substr(0, n);
            CHECK(utf8::valid(sub));
            if (n < s.size())
                CHECK(!utf8::cont((unsigned char)s[n])); // never cut inside a sequence
        }
        // Test EVERY code point boundary 0..count+2 for head
        size_t total_cp = utf8::count(s);
        for (size_t k = 0; k <= total_cp + 2; k++) {
            std::string sub = utf8::head(s, k);
            CHECK(utf8::valid(sub));
            CHECK(utf8::count(sub) == (k < total_cp ? k : total_cp));
        }
    }

    // 5e. utf8::player_name: valid ASCII/Cyrillic/CJK/Hungarian, control stripping, 24-cp limit
    {
        CHECK(utf8::player_name("Alice_01") == "Alice_01");
        CHECK(utf8::player_name("Иван\r\n\t\x01\x7F") == "Иван");
        CHECK(utf8::player_name(s_hu) == s_hu); // 22 code points <= 24
        CHECK(utf8::player_name(s_cjk) == s_cjk);

        std::string long_cyr = repeat_str("Ж", 40);
        std::string long_cjk = repeat_str("汉", 40);
        std::string long_hu = repeat_str("ő", 40);
        std::string long_emoji = repeat_str("\xF0\x9F\x98\x80", 40);
        for (const std::string& ls : {long_cyr, long_cjk, long_hu, long_emoji}) {
            std::string pn = utf8::player_name(ls);
            CHECK(utf8::valid(pn));
            CHECK(utf8::count(pn) == utf8::kNameMax);
        }
    }

    // 5f. Column width / CJK wide-char accounting
    CHECK(utf8::columns("abcd") == 4);
    CHECK(utf8::columns("Иван") == 4);
    CHECK(utf8::columns("Árvíz") == 5);
    CHECK(utf8::columns("联机") == 4); // 2 wide CJK chars = 4 columns
    CHECK(utf8::overlay_width("联机") == 36);
}

// -----------------------------------------------------------------------------
// 6. ARC-12: live Space HUD 2-arg strings have full 5-language kStrings[] coverage
// -----------------------------------------------------------------------------
void test_space_hud_5_lang_coverage()
{
    std::printf("ARC-12 Space HUD 5-language kStrings[] coverage\n");
    static constexpr const char* kSpaceHudKeys[] = {
        "RAID: ",
        "ECO: ",
        "MISSION: ",
        "%s's colony has an eco-disaster",
        "%s's colony eco-disaster is resolved",
        "%s's colony eco-disaster failed",
        "RAID DEFENSE (%s): %u raiders left",
        "RAID DEFENSE (%s)",
        "RAID DEFENSE: %u raiders left",
        "RAID DEFENSE IN PROGRESS",
        "ECO-DISASTER (%s): %u infected left",
        "ECO-DISASTER (%s)",
        "ECO-DISASTER: %u infected left",
        "ECO-DISASTER IN PROGRESS",
    };
    for (const char* key : kSpaceHudKeys) {
        CHECK(i18n::string_map().count(key) == 1);
        for (i18n::Lang l : kAllLangs) {
            const char* tr = i18n::tr_lang(l, key);
            CHECK(tr != nullptr && *tr != '\0');
            CHECK(utf8::valid(tr));
        }
        // RU, HU, and ZH must all differ from English (ES "ECO: " legitimately matches EN)
        CHECK(std::strcmp(i18n::tr_lang(i18n::Lang::Ru, key), key) != 0);
        CHECK(std::strcmp(i18n::tr_lang(i18n::Lang::Hu, key), key) != 0);
        CHECK(std::strcmp(i18n::tr_lang(i18n::Lang::Zh, key), key) != 0);
        if (std::strcmp(key, "ECO: ") != 0)
            CHECK(std::strcmp(i18n::tr_lang(i18n::Lang::Es, key), key) != 0);
    }
}

// SporeKit supplies the English reason separately from the localized toast and chat templates.
void test_previous_game_reasons()
{
    const char* const reasons[] = {
        "crashed", "stopped responding", "stopped with an error message", "kept faulting",
        "could not start", "closed right after an error", "closed with an error code",
    };
    for (const char* reason : reasons) {
        for (auto lang : kAllLangs) {
            const char* translated = i18n::tr_lang(lang, reason);
            CHECK(translated && *translated);
            CHECK((std::strcmp(translated, reason) == 0) == (lang == i18n::Lang::En));
        }
    }
}

void test_loading_silence()
{
    auto saved = i18n::lang();
    for (auto lang : kAllLangs) {
        i18n::set_lang(lang);
        CHECK(std::strcmp(i18n::peer_silence_text(false), i18n::peer_silence_text(true)) != 0);
        CHECK(std::strcmp(i18n::peer_silence_text(false), i18n::tr(" is not responding (game minimized or frozen?)")) == 0);
    }
    i18n::set_lang(i18n::Lang::Ru);
    CHECK(std::strstr(i18n::peer_silence_text(true), "загруз") != nullptr);
    i18n::set_lang(saved);
}

void test_adventure_invite()
{
    auto saved = i18n::lang();
    for (auto lang : kAllLangs) {
        i18n::set_lang(lang);
        std::string player(45, 'W'), title(180, 'W');
        std::string invite = i18n::adventure_invite_text(true, true, player, title);
        auto lines = notify_text::lines_of(invite, 432.f);
        CHECK(lines.front().find(i18n::tr("Join Adventure")) != std::string::npos);
        CHECK(invite.ends_with(player));
        CHECK(i18n::adventure_invite_text(true, false, player, title).starts_with(i18n::tr("Quick Play")));
        CHECK(i18n::adventure_invite_text(false, false, player, title).find(title) == std::string::npos);
    }
    i18n::set_lang(saved);
}

void test_previous_game_toast()
{
    // Render the actual report notification at the panel width from notify::show.
    int found = 0;
    for (const auto& e : i18n::strings()) {
        if (!std::strstr(e.en, "last game %s") || !std::strstr(e.en, "F9"))
            continue;
        ++found;
        for (auto lang : kAllLangs) {
            char text[320];
            std::snprintf(text, sizeof text, i18n::tr_lang(lang, e.en), i18n::tr_lang(lang, "crashed"),
                          "SporeCoop-report-20261228-201500.zip");
            auto lines = notify_text::lines_of(text, 560.f - 80.f - 48.f);
            CHECK(lines.front().starts_with("F9"));
            CHECK(!lines.back().ends_with("..."));
            CHECK(!std::strstr(text, "mods"));
        }
    }
    CHECK(found == 1);
}

void test_bug2156_party_difficulty_tooltip_all_locales()
{
    std::printf("BUG-2156: party difficulty tooltip matches Adventure 125%%/150%%/175%% and ordinary 135%%/170%%/200%% in all 5 locales\n");
    const auto& def = settings::kDefs[settings::kPartyDifficulty];

    // Preserve intended game balance rules for ordinary stages, Adventures, solo, Rivals, and fixed 200%.
    CHECK(party::percent(party::kAuto, 1) == 100);
    CHECK(party::percent(party::kAuto, 2) == 135);
    CHECK(party::percent(party::kAuto, 3) == 170);
    CHECK(party::percent(party::kAuto, 4) == 200);
    for (int n = 1; n <= 4; n++) {
        const int ga = adventure::resolve_ga_party_percent_tuned(true, party::kAuto, n, false);
        CHECK(ga == party::scenario_percent(party::kAuto, n, false));
        const int want = (n <= 1) ? 100 : (100 + 25 * (n - 1));
        CHECK(ga == want);
        CHECK(party::scenario_percent(party::kAuto, n, /*space_rivals=*/true) == 100);
        CHECK(party::scenario_percent(party::k200, n, false) == (n <= 1 ? 100 : 200));
    }

    const std::string p_r2 = std::to_string(party::percent(party::kAuto, 2)) + "%";
    const std::string p_r3 = std::to_string(party::percent(party::kAuto, 3)) + "%";
    const std::string p_r4 = std::to_string(party::percent(party::kAuto, 4)) + "%";
    const std::string p_g2 = std::to_string(party::scenario_percent(party::kAuto, 2, false)) + "%";
    const std::string p_g3 = std::to_string(party::scenario_percent(party::kAuto, 3, false)) + "%";
    const std::string p_g4 = std::to_string(party::scenario_percent(party::kAuto, 4, false)) + "%";
    const std::string p_solo = std::to_string(party::scenario_percent(party::kAuto, 1, false)) + "%";
    const std::string p_f200 = std::to_string(party::scenario_percent(party::k200, 2, false)) + "%";
    const std::string p_f300 = std::to_string(party::scenario_percent(party::k300, 2, false)) + "%";

    // Active captain phrasing per locale so players know Adventure scaling counts captains in the adventure.
    static constexpr const char* kCaptainPhrase[5] = {
        "active captains",
        "активным капитанам",
        "aktív kapitány",
        "capitanes activos",
        "队长",
    };

    for (int li = 0; li < 5; li++) {
        const i18n::Lang l = kAllLangs[li];
        const std::string title = i18n::setting_label(def.key, def.label, l);
        const std::string tip = i18n::setting_help(def.key, def.help, l);
        // Must match production i18n::format_party_difficulty_help() byte-for-byte in every locale.
        CHECK(tip == i18n::format_party_difficulty_help(l));
        CHECK(utf8::valid(tip));
        CHECK(tip.find("\xE2\x80\x94") == std::string::npos);

        // Ordinary Together stages auto curve (135%, 170%, 200%) in order.
        const size_t ord_r2 = tip.find(p_r2);
        const size_t ord_r3 = (ord_r2 != std::string::npos) ? tip.find(p_r3, ord_r2) : std::string::npos;
        const size_t ord_r4 = (ord_r3 != std::string::npos) ? tip.find(p_r4, ord_r3) : std::string::npos;
        CHECK(ord_r2 != std::string::npos && ord_r3 != std::string::npos && ord_r4 != std::string::npos);

        // Separate Adventure auto curve by active captains (125%, 150%, 175% in order after active-captain clause).
        const size_t cap_pos = tip.find(kCaptainPhrase[li]);
        const size_t adv_g2 = (cap_pos != std::string::npos) ? tip.find(p_g2, cap_pos) : std::string::npos;
        const size_t adv_g3 = (adv_g2 != std::string::npos) ? tip.find(p_g3, adv_g2) : std::string::npos;
        const size_t adv_g4 = (adv_g3 != std::string::npos) ? tip.find(p_g4, adv_g3) : std::string::npos;
        CHECK(cap_pos != std::string::npos && adv_g2 != std::string::npos && adv_g3 != std::string::npos &&
              adv_g4 != std::string::npos);

        // Solo/Rivals (100%) and fixed tiers (200%, 300%).
        CHECK(tip.find(p_solo) != std::string::npos);
        CHECK(tip.find(p_f200) != std::string::npos);
        CHECK(tip.find(p_f300) != std::string::npos);

        // Wraps cleanly within HUD tooltip box (8 lines at 590 px without truncation, even with Rivals suffix).
        bool trunc = false;
        auto lines = tooltip_wrap::wrap(title + " (live)\n" + tip, 590.f, 8, &trunc);
        CHECK(!trunc && lines.size() >= 2 && lines.size() <= 8);
        bool trunc_riv = false;
        auto lines_riv = tooltip_wrap::wrap(
            title + " (" + i18n::tr_lang(l, "off in Rivals") + ")\n" + tip + "\n" +
                i18n::tr_lang(l, "Off in Rivals stages (your value is kept if switched back to Together).") + "\n" +
                "Kept for Together: auto",
            590.f, 8, &trunc_riv);
        if (trunc_riv || lines_riv.size() > 8)
            std::printf("  rivals-wrap %s lines=%zu trunc=%d\n", i18n::lang_code(l), lines_riv.size(), (int)trunc_riv);
        CHECK(!trunc_riv && lines_riv.size() <= 8);
    }
}

} // namespace

int main()
{
    test_printf_extractor_selftest();
    test_kstrings_all_5_langs_and_format_parity();
    test_core_golden_fnv1a_hashes();
    test_tr_precedence_and_lang_api();
    test_redact_ip_error_exhaustive();
    test_utf8_exhaustive();
    test_space_hud_5_lang_coverage();
    test_previous_game_reasons();
    test_loading_silence();
    test_adventure_invite();
    test_previous_game_toast();
    test_bug2156_party_difficulty_tooltip_all_locales();

    std::printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
