// Host-side unit tests of the text handling: names, net strings, notification lines, overlay widths
// (BUG-0129, BUG-0159, BUG-0164). `text_tests --old` switches the fixes off: every check of a fixed
// bug must then fail.
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_set>

#include "busy_model.h"
#include "dna_ledger.h"
#include "i18n.h"
#include "net/buffer.h"
#include "net/utf8.h"
#include "notify_text.h"
#include "own_progress_logic.h"
#include "settings_core.h"
#include "tooltip_wrap.h"
#include "trace_rate.h"
#include "typed_text.h"

static int g_fail;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

static std::string rep(const char* s, int n)
{
    std::string r;
    for (int i = 0; i < n; i++)
        r += s;
    return r;
}

// BUG-0164: a str8 / str16 text longer than its limit is cut between two characters
static void test_str_cut()
{
    printf("net strings: never cut inside a UTF-8 character (BUG-0164)\n");
    std::string name = rep("\xD0\x96", 130); // 130 x "Ж": 260 bytes
    net::Writer w;
    w.str8(name);
    w.str16(rep("\xE5\xA4\xAA", 1500)); // 4500 bytes of "太"
    net::Reader r(w.data.data(), w.data.size());
    std::string a = r.str8(), b = r.str16();
    CHECK(r.ok());
    CHECK(utf8::valid(a));
    CHECK(utf8::valid(b));
    CHECK(a.size() == 254 && b.size() == 3999);
}

// BUG-0164: names are capped like the co-op window does it (24 characters)
static void test_names()
{
    printf("names: 24 characters, no control characters (BUG-0164)\n");
    CHECK(utf8::player_name(rep("\xD0\x96", 130)) == rep("\xD0\x96", 24));
    CHECK(utf8::player_name("Bob\n\x01") == "Bob");
    CHECK(utf8::player_name("\xE5\xA4\xAA\xE9\x83\x8E") == "\xE5\xA4\xAA\xE9\x83\x8E");
}

// BUG-0159: the overlay centres by letter cells, not bytes
static void test_width()
{
    printf("overlay width: letter cells, not bytes (BUG-0159)\n");
    int (*width)(const std::string&) = utf8::g_cut_fix ? utf8::overlay_width : [](const std::string& s) {
        return (int)s.size() * 9; // the code before
    };
    CHECK(width("Ivan") == width("\xD0\x98\xD0\xB2\xD0\xB0\xD0\xBD")); // "Иван"
    CHECK(width("\xE2\x96\xBA Bob") == 5 * 9);                          // "► Bob"
    CHECK(width("\xE5\xA4\xAA\xE9\x83\x8E") == 4 * 9);                  // "太郎": two wide characters
}

// BUG-0129: notification lines by characters, valid UTF-8; chat never guessed from its words
// BUG-1219: the Creature status block's "Pack: ..." line (99 letters, 891 px) went past the screen's right edge
static void test_wrap_fields()
{
    const std::string pack = "Pack: Alice close (regen)  |  rescue ready  |  joint hits 0, rescues 0  |  hits host 0, partners 0";
    auto l = utf8::wrap_fields(pack, "  |  ", 468);
    CHECK(l.size() == 2);
    for (auto& x : l)
        CHECK(utf8::overlay_width(x) <= 468);
    CHECK(l.size() == 2 && l[0] == "Pack: Alice close (regen)  |  rescue ready" &&
          l[1] == "joint hits 0, rescues 0  |  hits host 0, partners 0");
    CHECK(utf8::wrap_fields(pack, "  |  ", 2000).size() == 1 && utf8::wrap_fields(pack, "  |  ", 2000)[0] == pack);
    CHECK(utf8::wrap_fields("a long field", "  |  ", 9).size() == 1); // a field is never cut
    CHECK(utf8::wrap_fields("", "  |  ", 100).size() == 1);
    CHECK(utf8::wrap_fields("a  |  b", "  |  ", 9).size() == 2);
}

static void test_notify_lines()
{
    printf("notification lines: by characters, never inside one (BUG-0129)\n");
    std::string ru = "<Ivan> " + rep("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82 ", 8) + "\xD0\xB4\xD0\xB0"; // 65 characters
    size_t shown = 0;
    bool ok = true;
    for (auto& l : notify_text::lines_of(ru)) {
        ok &= utf8::valid(l);
        shown += utf8::count(l);
    }
    CHECK(ok);
    CHECK(shown * 10 >= utf8::count(ru) * 9); // at least 90 % shown (all 65 fit two lines of 46)
    std::string cjk = "<Li> " + rep("\xE5\xA4\xAA", 30);
    ok = true;
    for (auto& l : notify_text::lines_of(cjk))
        ok &= utf8::valid(l);
    CHECK(ok);
    // An unanswered prompt must not follow the player into a world load, even if a modal delayed the panel.
    CHECK(!notify_text::expired("social_prompt", true, 1., 6.));
    CHECK(notify_text::expired("social_prompt", false, 1., 6.));
    CHECK(notify_text::expired("social_prompt", false, 0., 0.));
    for (const char* kind : {"info", "chat", "vote", "join", "danger", "good", "leave"}) {
        const double life = notify_text::life_of(kind);
        CHECK(!notify_text::expired(kind, false, 0., 0.));
        CHECK(!notify_text::expired(kind, false, life, life));
        CHECK(notify_text::expired(kind, false, life + 1., life));
        CHECK(notify_text::expired(kind, true, life + 1., life));
    }
    // system lines with a colon are not chat; chat has its kind given by the caller
    CHECK(std::string(notify_text::kind_of("Offer sent: Bob: 5 spice")) != "chat");
    // the co-op window's chat: every part of a long line is kept
    std::string all;
    for (auto& l : notify_text::wrap(ru, 20))
        all += l + " ";
    CHECK(utf8::count(all) >= utf8::count(ru));
    // OOM toast (EN and RU) must fit cleanly in 2 lines with zero "..." truncation and stay inside the 560 px card
    for (const char* oom : {"Game is running out of memory (32-bit): save and restart soon",
                            "Мало памяти (32-бит Spore): сохранитесь и перезапустите игру"}) {
        auto ol = notify_text::lines_of(oom);
        CHECK(ol.size() <= 2);
        CHECK(std::string(notify_text::kind_of(oom)) == "danger");
        for (const auto& l : ol) {
            CHECK(utf8::valid(l));
            CHECK(l.find("...") == std::string::npos);
            CHECK(tooltip_wrap::measure(l) <= notify_text::kLinePx);
            CHECK(notify_text::text_width_px(l) <= 480.f);
        }
    }
    // Wide uppercase Cyrillic lines must never overflow past the slim 400 px toast label box (330 px wrap budget)
    auto wide_cyr = notify_text::lines_of(rep("\xD0\x96", 40)); // 40 x "Ж"
    CHECK(wide_cyr.size() >= 2 && wide_cyr.size() <= 3);
    size_t cyr_chars = 0;
    for (const auto& l : wide_cyr) {
        CHECK(utf8::valid(l));
        CHECK(l.find("...") == std::string::npos);
        CHECK(tooltip_wrap::measure(l) <= notify_text::kLinePx);
        CHECK(notify_text::text_width_px(l) <= 362.f);
        cyr_chars += utf8::count(l);
    }
    CHECK(cyr_chars == 40);
}

// the support log's rate limit (trace.h): a burst in full, the rest counted, summed up per window
static void test_trace_rate()
{
    printf("trace rate limit\n");
    trace::RateLimit r(10.0);
    int written = 0;
    for (int i = 0; i < 50; i++)
        written += r.allow("eat: own", 1.0 + i * 0.1, 5);
    written += r.allow("eat: sent", 2.0, 5);
    CHECK(written == 6);
    CHECK(r.take_summary(5.0).empty()); // the window still runs
    auto s = r.take_summary(11.5);
    CHECK(s.size() == 1 && s[0].first == "eat: own" && s[0].second.first == 45 && s[0].second.second == 50);
    CHECK(r.allow("eat: own", 12.0, 5)); // a new window
    CHECK(r.take_summary(30.0).empty()); // nothing dropped in it
}

// BUG-1027: the co-op line typed by the mod under the game's input lock: the limit in UTF-16 units, no DEL, whole pairs
static void test_locked_typing()
{
    printf("locked typing: characters against the limit, no DEL, emoji whole (BUG-1027)\n");
    std::u16string q;
    for (int i = 0; i < 30; i++)
        q += u'\u0416'; // 30 x "Ж"
    q += u'\u007F';     // DEL
    q += u"\U0001F600"; // an emoji: a surrogate pair
    bool enter = false;
    unsigned typed = 0;
    std::string t = typed_text::apply("", q, 24, enter, typed); // the name line (24)
    CHECK(utf8::count(t) == 24 && t == rep("\xD0\x96", 24));
    t = typed_text::apply("", q, 120, enter, typed); // the chat line (120)
    CHECK(t == rep("\xD0\x96", 30) + "\xF0\x9F\x98\x80"); // all 30, no DEL, the emoji as one character
    CHECK(utf8::valid(t) && t.find("\xEF\xBF\xBD") == std::string::npos);
    std::u16string bs = u"\b";
    t = typed_text::apply(t, bs, 120, enter, typed); // Backspace takes the whole emoji
    CHECK(t == rep("\xD0\x96", 30));
    std::u16string cut = u"ab\U0001F600"; // a pair that does not fit (2 units left of 3) is not split
    t = typed_text::apply("", cut, 3, enter, typed);
    CHECK(t == "ab");
    std::u16string go = u"x\ry";
    enter = false;
    t = typed_text::apply("", go, 120, enter, typed);
    CHECK(enter && t == "x");
}

// BUG-1584: UTF-8 multi-line tooltip wrapper & 5-language settings tooltip completeness
static void test_tooltip_wrap()
{
    printf("settings tooltips: multi-line UTF-8 wrap & 5-language completeness (BUG-1584)\n");
    // Explicit newline header + ASCII word wrap
    bool trunc = false;
    auto lines = tooltip_wrap::wrap("Friendly fire (live)\n"
                                    "on: players can hurt each other in Together stages; off: no friendly fire",
                                    260.f, 6, &trunc);
    CHECK(!trunc && lines.size() >= 3 && lines[0] == "Friendly fire (live)");
    for (const auto& ln : lines) {
        CHECK(utf8::valid(ln));
        CHECK(tooltip_wrap::measure(ln) <= 260.f);
    }

    // Russian Cyrillic UTF-8 wrapping (never splits a multi-byte sequence)
    auto ru = tooltip_wrap::wrap("Общая дипломатия (до старта)\n"
                                 "Вкл: войны, союзы и репутация с ИИ-империями синхронизируются на всех игроков.",
                                 320.f, 6, &trunc);
    CHECK(!trunc && ru.size() >= 3 && ru[0] == "Общая дипломатия (до старта)");
    for (const auto& ln : ru) {
        CHECK(utf8::valid(ln));
        CHECK(tooltip_wrap::measure(ln) <= 320.f);
    }

    // CJK wrapping without spaces
    std::string cjk_text = "独立资金 (开局前)\n"
                           "开: 每位玩家拥有独立孢币账户、独立支付开销并收取各自城市收入，适合对手模式。关: 共享国库。";
    auto zh = tooltip_wrap::wrap(cjk_text, 240.f, 6, &trunc);
    CHECK(!trunc && zh.size() >= 3);
    for (const auto& ln : zh) {
        CHECK(utf8::valid(ln));
        CHECK(tooltip_wrap::measure(ln) <= 240.f);
    }

    // Truncation adds "..." within max_px
    auto cut = tooltip_wrap::wrap("Title\nWord1 Word2 Word3 Word4 Word5 Word6 Word7 Word8 Word9 Word10", 140.f, 2, &trunc);
    CHECK(trunc && cut.size() == 2 && cut[1].size() >= 3 && cut[1].substr(cut[1].size() - 3) == "...");
    CHECK(utf8::valid(cut[1]) && tooltip_wrap::measure(cut[1]) <= 140.f);

    // Single-line flattening for coop.ui state
    CHECK(tooltip_wrap::single_line("Title (live)\nLine 1\r\nLine 2") == "Title (live) | Line 1 | Line 2");

    // Every session setting in all 5 languages has a non-empty detailed description that fits 7 lines at 650 px without truncation
    const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
    for (int id = 0; id < settings::kCount; id++) {
        const auto& d = settings::kDefs[id];
        for (i18n::Lang l : langs) {
            std::string title = i18n::setting_label(d.key, d.label, l);
            std::string help = i18n::setting_help(d.key, d.help, l);
            CHECK(!title.empty() && utf8::valid(title));
            CHECK(!help.empty() && utf8::valid(help));
            if (l != i18n::Lang::En)
                CHECK(help != d.help); // every setting must actually be translated in RU/HU/ES/ZH
            bool t = false;
            auto w = tooltip_wrap::wrap(title + " (scope)\n" + help, 590.f, 8, &t);
            if (t || w.size() < 2)
                printf("  setting %s lang=%s lines=%zu trunc=%d\n", d.key, i18n::lang_code(l), w.size(), (int)t);
            CHECK(!t && w.size() >= 2 && w.size() <= 8);
            for (const auto& ln : w)
                CHECK(utf8::valid(ln));
        }
    }
}

static void test_v087_toast_and_ellipsis()
{
    printf("v0.8.7: word-boundary fit_ellipsis, 3-line adaptive toasts, IP masking, dna_pace i18n (BUG-1692, BUG-1694)\n");
    // Word-boundary ellipsis truncation: never emit mid-word stubs like "fr..." or "ar..."
    {
        std::string cut = tooltip_wrap::fit_ellipsis("You can jump to your friend's star system", 215.f);
        CHECK(utf8::valid(cut));
        CHECK(tooltip_wrap::measure(cut) <= 215.f);
        CHECK(cut.size() >= 3 && cut.substr(cut.size() - 3) == "...");
        // Must end on a whole word from the original string ("your..."), never a sliced prefix ("fr...")
        std::string body = cut.substr(0, cut.size() - 3);
        CHECK(body == "You can jump to your" || body == "You can jump to");

        // Cyrillic word-boundary truncation
        std::string ru_cut = tooltip_wrap::fit_ellipsis(
            "\xD0\x94\xD1\x80\xD0\xB0\xD1\x84\xD1\x82 \xD0\xBD\xD0\xB0\xD1\x87\xD0\xB0\xD0\xBB\xD1\x81\xD1\x8F \xD1\x81\xD0\xBA\xD0\xBE\xD0\xBF\xD0\xB8\xD1\x80\xD1\x83\xD0\xB9\xD1\x82\xD0\xB5 \xD0\xBD\xD0\xB0\xD0\xB3\xD1\x80\xD0\xB0\xD0\xB4\xD1\x8B",
            220.f);
        CHECK(utf8::valid(ru_cut) && tooltip_wrap::measure(ru_cut) <= 220.f);
        CHECK(ru_cut.size() >= 3 && ru_cut.substr(ru_cut.size() - 3) == "...");
        CHECK(ru_cut.substr(0, ru_cut.size() - 3) == "\xD0\x94\xD1\x80\xD0\xB0\xD1\x84\xD1\x82 \xD0\xBD\xD0\xB0\xD1\x87\xD0\xB0\xD0\xBB\xD1\x81\xD1\x8F");
    }

    // 3-line adaptive toast wrapping and slim Cosmic Glass card height (36/52/68 px)
    {
        std::string long_msg = "DERMOGEN proposed an alliance to you: open F9 -> Rivals to accept or decline before the catch-up timer finishes for everyone";
        auto ls = notify_text::lines_of(long_msg);
        CHECK(ls.size() == 3);
        CHECK(notify_text::card_height_px(1) == 36.f);
        CHECK(notify_text::card_height_px(2) == 52.f);
        CHECK(notify_text::card_height_px(3) == 68.f);
        for (const auto& ln : ls) {
            CHECK(utf8::valid(ln));
            CHECK(tooltip_wrap::measure(ln) <= notify_text::kLinePx);
        }
    }

    // Streamer mode IP masking covers IPv4, IPv4:port, comma-separated interfaces, hostnames
    {
        CHECK(i18n::mask_ip_address("192.168.1.42:56890") == "***.***.***.***:56890");
        CHECK(i18n::mask_ip_address("10.0.0.5:56890, 192.168.1.5:56890") == "***.***.***.***:56890");
        CHECK(i18n::mask_ip_address("203.0.113.9") == "***.***.***.***");
        CHECK(i18n::mask_ip_address("myhost.example.com:56890") == "***.***.***.***:56890");
    }

    // BUG-1694: Russian all.dna_pace label renamed and 1/N jargon removed across all 5 languages
    {
        std::string ru_lbl = i18n::setting_label("all.dna_pace", settings::kDefs[settings::kDnaPace].label, i18n::Lang::Ru);
        CHECK(ru_lbl == "\xD0\x94\xD0\xB5\xD0\xBB\xD0\xB8\xD1\x82\xD1\x8C \xD0\x94\xD0\x9D\xD0\x9A \xD0\xB8 \xD0\xB5\xD0\xB4\xD1\x83 \xD0\xBC\xD0\xB5\xD0\xB6\xD0\xB4\xD1\x83 \xD0\xB8\xD0\xB3\xD1\x80\xD0\xBE\xD0\xBA\xD0\xB0\xD0\xBC\xD0\xB8");
        const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (i18n::Lang l : langs) {
            std::string h = i18n::setting_help("all.dna_pace", settings::kDefs[settings::kDnaPace].help, l);
            CHECK(h.find("1/N") == std::string::npos);
        }
    }
}

// BUG-1760 / BUG-1762: i18n table integrity (zero duplicate keys, zero em dashes, all 5 languages valid UTF-8),
// F9 hotkey consistency, Hide IP DNS/error redaction, and UTF-8 safe planet/host truncation.
static void test_i18n_integrity_and_privacy()
{
    printf("i18n integrity, F9 hotkeys, Hide IP DNS redaction, UTF-8 safe truncation (BUG-1760, BUG-1762)\n");
    std::unordered_set<std::string> seen;
    for (const auto& e : i18n::strings()) {
        CHECK(e.en && *e.en);
        CHECK(e.ru && *e.ru);
        CHECK(e.hu && *e.hu);
        CHECK(e.es && *e.es);
        CHECK(e.zh && *e.zh);
        bool inserted = seen.insert(e.en).second;
        if (!inserted)
            printf("  duplicate i18n key: '%s'\n", e.en);
        CHECK(inserted);
        for (const char* s : {e.en, e.ru, e.hu, e.es, e.zh}) {
            std::string sv = s ? s : "";
            CHECK(utf8::valid(sv));
            CHECK(sv.find("\xE2\x80\x94") == std::string::npos); // zero U+2014 em dashes
        }
    }
    for (const auto& st : i18n::settings()) {
        for (int i = 0; i < 4; i++) {
            std::string l = st.label[i] ? st.label[i] : "";
            std::string h = st.help[i] ? st.help[i] : "";
            CHECK(utf8::valid(l) && l.find("\xE2\x80\x94") == std::string::npos);
            CHECK(utf8::valid(h) && h.find("\xE2\x80\x94") == std::string::npos);
        }
    }

    // F9 hotkey fix in all 5 languages (no leftover F5 references)
    const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
    for (i18n::Lang l : langs) {
        std::string city = i18n::tr_lang(l, " (owner can transfer it in F9)");
        std::string spice = i18n::tr_lang(l, "Dropped spice is local: use the Co-op menu (F9 -> Space) to gift spice to partners");
        CHECK(city.find("F9") != std::string::npos && city.find("F5") == std::string::npos);
        CHECK(spice.find("F9") != std::string::npos && spice.find("F5") == std::string::npos);
        if (l != i18n::Lang::En) {
            CHECK(std::string(i18n::tr_lang(l, "Cannot join: ")) != "Cannot join: ");
            CHECK(std::string(i18n::tr_lang(l, "Your name: ")) != "Your name: ");
            CHECK(std::string(i18n::tr_lang(l, "Still saving the previous session report")) != "Still saving the previous session report");
            CHECK(std::string(i18n::tr_lang(l, "The host refused your report (")) != "The host refused your report (");
            CHECK(std::string(i18n::tr_lang(l, "Camera FOV: default")) != "Camera FOV: default");
            CHECK(std::string(i18n::tr_lang(l, "a new creature part")) != "a new creature part");
            CHECK(std::string(i18n::tr_lang(l, "Launch and join the host's active Galactic Adventure")) !=
                  "Launch and join the host's active Galactic Adventure");
            CHECK(std::string(i18n::tr_lang(l, "Warrior")) != "Warrior");
            // BUG-1818 (Wave 2B): newly added UI & gameplay strings localized across all 5 languages
            CHECK(std::string(i18n::tr_lang(l, " (off in Rivals)")) != " (off in Rivals)");
            CHECK(std::string(i18n::tr_lang(l, "Not yet")) != "Not yet");
            CHECK(std::string(i18n::tr_lang(l, "Veto")) != "Veto");
            CHECK(std::string(i18n::tr_lang(l, "Send $500 to ")) != "Send $500 to ");
            CHECK(std::string(i18n::tr_lang(l, "Revive CD: ")) != "Revive CD: ");
            CHECK(std::string(i18n::tr_lang(l, "Copy this reward from the winner's draft pool (pays winner +%s).")) !=
                  "Copy this reward from the winner's draft pool (pays winner +%s).");
        }
    }

    // Hide IP error & DNS failure redaction
    {
        std::string r1 = i18n::redact_ip_error("cannot resolve secret.home.dyndns.org", "secret.home.dyndns.org:56890");
        CHECK(r1 == "cannot resolve ***.***.***.***");
        CHECK(r1.find("secret") == std::string::npos);

        std::string r2 = i18n::redact_ip_error("cannot resolve 192.168.1.42");
        CHECK(r2 == "cannot resolve ***.***.***.***");
        CHECK(r2.find("192.168") == std::string::npos);

        std::string r3 = i18n::redact_ip_error("cannot resolve bad-private-host");
        CHECK(r3 == "cannot resolve ***.***.***.***");

        std::string r4 = i18n::redact_ip_error("Connecting to 203.0.113.9:56890...");
        CHECK(r4 == "Connecting to ***.***.***.***:56890...");

        std::string r5 = i18n::redact_ip_error("Connecting to my.vpn.host:56890...", "my.vpn.host:56890");
        CHECK(r5 == "Connecting to ***.***.***.***:56890...");

        std::string r6 = i18n::redact_ip_error("session full");
        CHECK(r6 == "session full");
    }

    // UTF-8 safe planet and host name truncation (never splits Cyrillic/CJK/accented sequences)
    {
        const std::string samples[] = {
            "\xD0\x9F\xD0\xBB\xD0\xB0\xD0\xBD\xD0\xB5\xD1\x82\xD0\xB0\xD0\xA1\xD0\xBE\xD0\xB4\xD1\x80\xD1\x83\xD0\xB6\xD0\xB5\xD1\x81\xD1\x82\xD0\xB2\xD0\xBE\xD0\x94\xD0\xBB\xD0\xB8\xD0\xBD\xD0\xBD\xD0\xB0\xD1\x8F",
            "\xE8\xB6\x85\xE7\xBA\xA7\xE6\x97\xA0\xE6\x95\x8C\xE9\x95\xBF\xE5\x90\x8D\xE5\xAD\x97\xE8\xA1\x8C\xE6\x98\x9F\xE4\xB8\x96\xE7\x95\x8C\xE6\xB5\x8B\xE8\xAF\x95\xE6\x98\x9F\xE7\x90\x83",
            "Magyarorsz\xC3\xA1gBolyg\xC3\xB3Hossz\xC3\xBA\xC3\x89kezetesN\xC3\xA9v",
        };
        for (const auto& s : samples) {
            for (size_t lim : {size_t(11), size_t(13), size_t(17), size_t(19)}) {
                std::string cut = utf8::count(s) > lim + 1 ? utf8::head(s, lim) + "." : s;
                CHECK(utf8::valid(cut));
                CHECK(cut.find("\xEF\xBF\xBD") == std::string::npos);
                CHECK(utf8::count(cut) <= lim + 1);
            }
        }
    }
}

// BUG-1797 (DESIGN-03/04) & BUG-1799 (DESIGN-14): selective lobby pending overlay, adventure.shared in Rivals,
// and 5-language notification kind classification.
static void test_bug1797_1799_settings_and_notify_kind()
{
    printf("settings selective pending, adventure.shared in Rivals, 5-lang notify kind_of (DESIGN-03/04/14)\n");

    // DESIGN-04: adventure.shared stays enabled in Rivals (off_in_rivals == false, not disabled by Rivals preset)
    {
        using namespace settings;
        CHECK(!kDefs[kAdventureShared].off_in_rivals);
        CHECK(rivals_preset_value(kAdventureShared) == -1);
        Values defs;
        Values cur = defs;
        CHECK(apply_mode_preset_values(cur, defs, true) > 0);
        CHECK(cur.v[kAdventureShared] == 1);
    }

    // DESIGN-03: editing 1 unrelated setting after previewing All rivals must NOT stamp Rivals preset onto a Together save
    {
        using namespace settings;
        Values defs;
        Values stored_together = defs;
        stored_together.v[kFriendlyFire] = 0;
        stored_together.v[kSwitchVote] = 1;
        stored_together.v[kCivOwnMoney] = 0;
        stored_together.v[kPlayerLimit] = 4;

        Values lobby_rivals = defs;
        apply_mode_preset_values(lobby_rivals, defs, true);
        lobby_rivals.v[kPlayerLimit] = 3; // user tweaked 1 unrelated lobby setting

        bool pending_key[kCount] = {};
        Values pending_vals = defs;
        pending_key[kPlayerLimit] = true;
        pending_vals.v[kPlayerLimit] = 3;

        // Opening an existing Together save overlays ONLY kPlayerLimit=3; all 25 Together settings stay intact!
        Values cur = lobby_rivals;
        Opened o = on_world_open_selective(pending_key, pending_vals, true, stored_together, defs, true, lobby_rivals, cur);
        CHECK(o == Opened::Pending);
        CHECK(cur.v[kPlayerLimit] == 3);
        CHECK(cur.v[kFriendlyFire] == 0 && cur.v[kSwitchVote] == 1 && cur.v[kCivOwnMoney] == 0 &&
              cur.v[kPackRescue] == 1 && cur.v[kSpaceContracts] == 1);

        // Opening a brand-new world (!has_stored) applies sticky lobby_rivals + kPlayerLimit=3 cleanly!
        // GD-02/GD-65 (BUG-1817): Rivals preset keeps kFriendlyFire=0 and preserves off_in_rivals keys (e.g. kSwitchVote=1)
        // while setting kCivOwnMoney=1, kSpaceRivals=1, kCreatureMode=0.
        cur = defs;
        o = on_world_open_selective(pending_key, pending_vals, false, stored_together, defs, true, lobby_rivals, cur);
        CHECK(o == Opened::Pending);
        CHECK(cur.v[kPlayerLimit] == 3 && cur.v[kFriendlyFire] == 0 && cur.v[kCivOwnMoney] == 1 &&
              cur.v[kSpaceRivals] == 1 && cur.v[kSwitchVote] == 1 && cur.v[kAdventureShared] == 1);
    }

    // DESIGN-14: 5-language notify_text::kind_of() classifies danger/good/leave/join/vote in EN/RU/HU/ES/ZH
    {
        const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
        for (i18n::Lang l : langs) {
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "Game is running out of memory (32-bit): save and restart soon"))) == "danger");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "%s declared war on %s!"))) == "danger");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " was not revived in time"))) == "danger");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "You are down: a partner standing next to you revives you. Hold G to give up."))) == "danger");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " revived "))) == "good");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "%s and %s are now allies"))) == "good");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " left"))) == "leave");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "Disconnected: "))) == "leave");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " joined the session"))) == "join");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "Connected to host"))) == "join");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " wants to fire a superweapon"))) == "vote");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, " wants to move on to the Tribe stage"))) == "vote");
            CHECK(std::string(notify_text::kind_of(i18n::tr_lang(l, "%s proposed an alliance to you (F9 -> Rivals)"))) == "vote");
        }
        CHECK(notify_text::life_of("danger") == 10.0);
        CHECK(notify_text::life_of("vote") == 10.0);
    }
}

static void test_wave2_i18n_and_ui()
{
    printf("Wave 2: 5-language sweep, party_difficulty 200%%/4x tooltip, LAN hint, Tribal Outfitter toast (BUG-1852/1853/1858)\n");
    const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
    const i18n::Lang non_en[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};

    // Group difficulty label (no untranslated "GA" in RU) and Auto (135%/170%/200%) + 300% tooltip across all 5 languages (BUG-1852, BUG-2076)
    {
        std::string ru_lbl = i18n::setting_label("all.party_difficulty", settings::kDefs[settings::kPartyDifficulty].label, i18n::Lang::Ru);
        CHECK(ru_lbl.find("GA") == std::string::npos);
        for (i18n::Lang l : langs) {
            std::string h = i18n::setting_help("all.party_difficulty", settings::kDefs[settings::kPartyDifficulty].help, l);
            CHECK(h.find("135%") != std::string::npos && h.find("170%") != std::string::npos);
            CHECK(h.find("200%") != std::string::npos && h.find("300%") != std::string::npos);
            CHECK(h.find("125%") != std::string::npos && h.find("150%") != std::string::npos);
            CHECK(h.find("4") != std::string::npos);
        }
    }

    // Core Wave 2 localized keys exist and are translated in all 4 non-EN languages
    const char* const kWave2Keys[] = {
        " (LAN only - VPN/port-forward)",
        " (LAN: VPN/port)",
        "ready %d/%d",
        "%s (host) is in the Tribal Outfitter: you keep playing until %s is back",
        "Autosave completed",
        "Move closer to socialize",
        "Shared Chieftain control until new tribe members are born",
        "Answer it: ",
        "Sing",
        "Dance",
        "Charm",
        "Pose",
        "Impressing: %d%%",
        "Pack: %s  |  rescue %s  |  joint hits %u, rescues %u  |  hits host %u, partners %u",
        "an editor is open (the world is sent when the host is back in the stage)",
        "the pause menu is open",
        "Sporepedia is open",
        "+%d DNA from %s's hunt",
        "pincer attack: +50% damage",
        "duet: friendship grows faster",
        "failed to show %s",
        " appeared in the world",
    };
    for (const char* k : kWave2Keys) {
        CHECK(i18n::string_map().count(k) == 1);
        for (i18n::Lang l : non_en) {
            std::string tr = i18n::tr_lang(l, k);
            CHECK(!tr.empty() && utf8::valid(tr) && tr != k);
        }
    }

    // Pure headers (busy_model, dna_ledger, own_progress_logic) localize dynamically when i18n::g_lang switches
    {
        busy_model::Edge ed{busy_model::State::None, busy_model::State::Editor, 0};
        i18n::set_lang(i18n::Lang::En);
        std::string en_outfitter = busy_model::note(ed, "Host", busy_model::Act::Local, 2);
        std::string en_dna = dna_ledger::notice_text({dna_ledger::Cause::Hunt, 2, 12}, "Bob", false);
        std::string en_prog = own_progress::remind_text("Bob");
        CHECK(en_outfitter.find("Tribal Outfitter") != std::string::npos);
        CHECK(en_dna == "+12 DNA from Bob's hunt");
        CHECK(en_prog == "Your bar is full: still waiting for Bob");
        for (i18n::Lang l : non_en) {
            i18n::set_lang(l);
            std::string lo = busy_model::note(ed, "Host", busy_model::Act::Local, 2);
            std::string ld = dna_ledger::notice_text({dna_ledger::Cause::Hunt, 2, 12}, "Bob", false);
            std::string lp = own_progress::remind_text("Bob");
            CHECK(utf8::valid(lo) && lo != en_outfitter && lo.find("Host") != std::string::npos);
            CHECK(utf8::valid(ld) && ld != en_dna && ld.find("12") != std::string::npos && ld.find("Bob") != std::string::npos);
            CHECK(utf8::valid(lp) && lp != en_prog && lp.find("Bob") != std::string::npos);
        }
        i18n::set_lang(i18n::Lang::En);
    }
}

static void test_bug2019_2020_2021_i18n_and_layout()
{
    printf("BUG-2019/2020/2021: 5-lang stream audit keys, RU plurals, capitalization, F9 Settings tag width & toast wrap\n");
    const i18n::Lang langs[5] = {i18n::Lang::En, i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};
    const i18n::Lang non_en[4] = {i18n::Lang::Ru, i18n::Lang::Hu, i18n::Lang::Es, i18n::Lang::Zh};

    const char* const kAuditKeys[] = {
        // BUG-2019: version mismatch, Rivals reasons, shared res, disconnect, autoupdate, Civ/Tribe/Creature notices
        "%s plays SporeCoop %s; you have SporeCoop %s: some things may not match",
        "%s plays %s; you have %s: some things may not match",
        "an older SporeCoop (before 0.7.4)",
        "species impressed", "trade route", "allied trade", "npc alliance", "npc diplomacy",
        "city subjugated", "alliance gift", "tribe music", "tribe conquered", "tribe allied",
        "mission", "trade", "gift", "space", "allied empires", "console",
        "%s earned %.0f food (shared)", "%s spent %.0f food (shared)",
        "%s earned %.0f money (shared)", "%s spent %.0f money (shared)",
        "host closed the session", "no answer from host (timeout)", "connection to host lost (timeout)",
        "rejected: invalid player id from host",
        "the host closed the connection: too much data was waiting for this game",
        "the host closed the connection: this game sent more data than the host can read",
        "rejected: ", "cannot resolve ", " (the name server does not answer)",
        "SporeCoop %s is available: open Co-op and press Update",
        "SporeCoop %s is installed: restart Spore to use it",
        "The update failed: %s",
        "Red", "Blue", "Green", "Yellow", "Purple", "Orange", "Cyan", "Pink", "Teal", "Brown",
        "Military", "Religious", "Economic",
        "%s reclaimed their rival nation",
        "%s took command of a %s rival nation",
        "%s took command of the %s %s rival nation",
        "%s took command of the %s %s nation",
        "superweapon: not fired (not enough money of your own, or it cannot fire now)",
        "superweapon blocked: rival capitals are inviolable",
        "superweapon refused: need %.0f Sporebucks (have %.0f)",
        "superweapon: not fired (locked or cooling down)",
        "planner: not enough Sporebucks (need %.0f, have %.0f)",
        "planner: not enough Sporebucks (need %.0f)",
        "the city was not bought: not enough money or no trade route in the host's game",
        "the city was not bought: the host has that city open in the planner",
        "Air vehicles unlock at 4 cities",
        "Rival capitals cannot be bought out",
        "Rival capital is protected from superweapons",
        "Waiting for players to load into Civilization...",
        "City Planner paused: rival waiting",
        "Creature draft payout: +%d food!",
        "Tribe quota: you own %d/%d, %d slot(s) reserved for teammates",
        "Tribal Outfitter opens",
        "Rescue unavailable: partner too far",
        "Rescue unavailable: partner in editor",
        "partner too far", "partner in editor",
        // BUG-2020 & BUG-2021
        ": they are in your editor too",
        "Evolution starts", "The editor opens",
        "off (Rivals)", "Kept for Together: %s",
        " (next stage)", "Skip catch-up",
        " [high tier: blocked at start]",
    };
    for (const char* k : kAuditKeys) {
        CHECK(i18n::string_map().count(k) == 1);
        for (i18n::Lang l : non_en) {
            std::string tr = i18n::tr_lang(l, k);
            CHECK(!tr.empty() && utf8::valid(tr) && tr != k);
        }
    }

    // BUG-2020: Russian parts unlock plural forms (1 / 2-4 / 5-20 / 21 / 22-24 / 25) and plural editor suffix
    CHECK(i18n::parts_count_text(1, false, i18n::Lang::Ru) == "новую часть существа");
    CHECK(i18n::parts_count_text(2, false, i18n::Lang::Ru) == "2 новые части существа");
    CHECK(i18n::parts_count_text(4, false, i18n::Lang::Ru) == "4 новые части существа");
    CHECK(i18n::parts_count_text(5, false, i18n::Lang::Ru) == "5 новых частей существа");
    CHECK(i18n::parts_count_text(11, false, i18n::Lang::Ru) == "11 новых частей существа");
    CHECK(i18n::parts_count_text(14, false, i18n::Lang::Ru) == "14 новых частей существа");
    CHECK(i18n::parts_count_text(21, false, i18n::Lang::Ru) == "21 новую часть существа");
    CHECK(i18n::parts_count_text(23, false, i18n::Lang::Ru) == "23 новые части существа");
    CHECK(i18n::parts_count_text(1, true, i18n::Lang::Ru) == "новую часть клетки");
    CHECK(i18n::parts_count_text(3, true, i18n::Lang::Ru) == "3 новые части клетки");
    CHECK(i18n::parts_count_text(5, true, i18n::Lang::Ru) == "5 новых частей клетки");
    CHECK(std::string(i18n::parts_in_editor_suffix(1, i18n::Lang::Ru)) == ": она уже есть и в вашем редакторе");
    CHECK(std::string(i18n::parts_in_editor_suffix(2, i18n::Lang::Ru)) == ": они уже есть и в вашем редакторе");
    CHECK(std::string(i18n::parts_in_editor_suffix(1, i18n::Lang::En)) == ": it is in your editor too");
    CHECK(std::string(i18n::parts_in_editor_suffix(3, i18n::Lang::En)) == ": they are in your editor too");

    // BUG-2020: evolution offer RU wording completed & Civ queued-order phrases capitalized in RU/HU/ES
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, " evolves now: press Evolve now (F9) to evolve yours too")) ==
          " эволюционирует: нажмите «Эволюция» (F9), чтобы присоединиться");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "your command")) == "Ваш приказ");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "your purchase")) == "Ваша покупка");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "selling your vehicle")) == "Продажа техники");
    CHECK(std::string(i18n::tr_lang(i18n::Lang::Ru, "your purchase of the city")) == "Покупка города");

    // BUG-2020: wide Cyrillic uppercase toast wraps cleanly inside label_max - 48 px (432 px on 560 px card)
    {
        auto ls = notify_text::lines_of("У нации DERMOGEN новые постройки и техника", 432.f);
        CHECK(ls.size() >= 1 && ls.size() <= 2);
        for (const auto& ln : ls) {
            CHECK(utf8::valid(ln));
            CHECK(tooltip_wrap::measure(ln) <= 432.f);
        }
    }

    // BUG-2021: F9 Settings Rivals tag fits the 160 px tag box in all 5 languages, and all 38 RU labels fit 370 px untruncated
    for (i18n::Lang l : langs) {
        std::string tag = i18n::tr_lang(l, "off (Rivals)");
        CHECK(tooltip_wrap::measure(tag) <= 156.f);
    }
    for (int id = 0; id < settings::kCount; id++) {
        const auto& d = settings::kDefs[id];
        std::string ru_lbl = i18n::setting_label(d.key, d.label, i18n::Lang::Ru);
        CHECK(tooltip_wrap::measure(ru_lbl) <= 370.f);
    }
}

int main(int argc, char** argv)
{
    if (argc == 2 && !strcmp(argv[1], "--old")) {
        utf8::g_cut_fix = false;
        notify_text::g_fix = false;
        typed_text::g_utf16_fix = false;
        printf("text fixes OFF\n");
    }
    test_str_cut();
    test_names();
    test_width();
    test_notify_lines();
    test_wrap_fields();
    test_trace_rate();
    test_locked_typing();
    test_tooltip_wrap();
    if (notify_text::g_fix) {
        test_v087_toast_and_ellipsis();
        test_i18n_integrity_and_privacy();
        test_bug1797_1799_settings_and_notify_kind();
        test_wave2_i18n_and_ui();
        test_bug2019_2020_2021_i18n_and_layout();
    }
    printf(g_fail ? "FAILED (%d)\n" : "ALL OK\n", g_fail);
    return g_fail ? 1 : 0;
}
