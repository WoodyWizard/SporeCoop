// SporeCoop CompatHub - Portable Mod Catalog, Matcher, Aggregator & Peer Diff
//
// Pure C++20 portable implementation (NO Win32 headers, NO coop_state.h).
// Compiles identically under 32-bit MinGW-Clang and Linux host ASan/UBSan tests.
#include "compathub_catalog.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace compathub {
namespace {

inline constexpr uint64_t kFnvOffsetBasis64     = 14695981039346656037ull;
inline constexpr uint64_t kFnvPrime64           = 1099511628211ull;
inline constexpr size_t   kMaxSlugLen           = 64u;
inline constexpr size_t   kMaxSerializedCsvBytes = 4096u;
inline constexpr size_t   kMaxParsedSlugs       = 256u;

char ascii_tolower(char c) noexcept
{
    const unsigned char u = static_cast<unsigned char>(c);
    if (u >= 'A' && u <= 'Z')
        return static_cast<char>(u + ('a' - 'A'));
    return c;
}

bool is_ascii_space(char c) noexcept
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

std::string_view trim_ascii(std::string_view sv) noexcept
{
    while (!sv.empty() && is_ascii_space(sv.front()))
        sv.remove_prefix(1u);
    while (!sv.empty() && is_ascii_space(sv.back()))
        sv.remove_suffix(1u);
    return sv;
}

bool starts_with(std::string_view sv, std::string_view prefix) noexcept
{
    return sv.size() >= prefix.size() && sv.substr(0u, prefix.size()) == prefix;
}

bool ends_with(std::string_view sv, std::string_view suffix) noexcept
{
    return sv.size() >= suffix.size() && sv.substr(sv.size() - suffix.size()) == suffix;
}

std::string to_lower_ascii(std::string_view sv)
{
    std::string out;
    out.reserve(sv.size());
    for (char c : sv)
        out.push_back(ascii_tolower(c));
    return out;
}

std::string normalize_path_lower(std::string_view input)
{
    const std::string_view sv = trim_ascii(input);
    std::string out;
    out.reserve(sv.size());
    for (char c : sv) {
        if (c == '\\')
            out.push_back('/');
        else
            out.push_back(ascii_tolower(c));
    }
    return out;
}

std::string extract_basename_lower(std::string_view input)
{
    std::string_view sv = trim_ascii(input);
    const size_t sep = sv.find_last_of("/\\");
    if (sep != std::string_view::npos)
        sv.remove_prefix(sep + 1u);
    return to_lower_ascii(sv);
}

std::string_view strip_load_prefixes(std::string_view base) noexcept
{
    while (!base.empty()) {
        if (base.front() == '!' || base.front() == '_') {
            base.remove_prefix(1u);
        } else if (base.size() >= 2u && base[0] == 'z' && base[1] == '_') {
            base.remove_prefix(2u);
        } else {
            break;
        }
    }
    return base;
}

bool wildcard_match(std::string_view pat, std::string_view str) noexcept
{
    size_t pi = 0u;
    size_t si = 0u;
    size_t star_pi = std::string_view::npos;
    size_t star_si = 0u;

    while (si < str.size()) {
        if (pi < pat.size() && pat[pi] == '*') {
            star_pi = pi++;
            star_si = si;
        } else if (pi < pat.size() && pat[pi] == str[si]) {
            ++pi;
            ++si;
        } else if (star_pi != std::string_view::npos) {
            pi = star_pi + 1u;
            si = ++star_si;
        } else {
            return false;
        }
    }
    while (pi < pat.size() && pat[pi] == '*')
        ++pi;
    return pi == pat.size();
}

bool is_valid_slug(std::string_view slug) noexcept
{
    if (slug.empty() || slug.size() > kMaxSlugLen)
        return false;
    if (slug.front() == '-' || slug.back() == '-')
        return false;
    for (char c : slug) {
        const bool ok = (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-';
        if (!ok)
            return false;
    }
    return true;
}

uint64_t fnv1a64_byte(uint64_t h, uint8_t b) noexcept
{
    h ^= static_cast<uint64_t>(b);
    h *= kFnvPrime64;
    return h;
}

uint64_t fnv1a64_bytes(uint64_t h, std::string_view sv) noexcept
{
    for (char c : sv)
        h = fnv1a64_byte(h, static_cast<uint8_t>(c));
    return h;
}

std::vector<std::string> collect_sorted_gameplay_slugs(const MatchSummary& summary)
{
    std::vector<std::string> slugs;
    slugs.reserve(summary.matched.size());
    for (const auto& m : summary.matched) {
        if (!m.profile || m.profile->tier != kTierGameplay || !m.profile->slug)
            continue;
        const std::string_view sv(m.profile->slug);
        if (is_valid_slug(sv))
            slugs.emplace_back(sv);
    }
    std::sort(slugs.begin(), slugs.end());
    slugs.erase(std::unique(slugs.begin(), slugs.end()), slugs.end());
    return slugs;
}

} // namespace

std::vector<const ModProfile*> all_profiles()
{
    size_t na = 0u;
    size_t nb = 0u;
    size_t nc = 0u;
    const ModProfile* a = entries_a(&na);
    const ModProfile* b = entries_b(&nb);
    const ModProfile* c = entries_c(&nc);

    std::vector<const ModProfile*> out;
    out.reserve(na + nb + nc);

    if (a) {
        for (size_t i = 0u; i < na; ++i)
            out.push_back(&a[i]);
    }
    if (b) {
        for (size_t i = 0u; i < nb; ++i)
            out.push_back(&b[i]);
    }
    if (c) {
        for (size_t i = 0u; i < nc; ++i)
            out.push_back(&c[i]);
    }

    std::sort(out.begin(), out.end(), [](const ModProfile* lhs, const ModProfile* rhs) {
        return lhs->index < rhs->index;
    });
    return out;
}

bool is_vanilla_stock_file(const std::string& filename_lower)
{
    const std::string base = extract_basename_lower(filename_lower);
    if (base.empty())
        return false;

    // Official BP1 (Creepy & Cute) and BP2 (Dr. Pepper Bot Parts) are NOT excluded here:
    // CompatHub explicitly detects and tracks them as content packs (#55 and #10).
    static constexpr const char* const kExactStockFiles[] = {
        "spore_game.package",
        "spore_graphics.package",
        "spore_audio1.package",
        "spore_audio2.package",
        "spore_content.package",
        "spore_pack_03.package",
        "spore_ep1_data.package",
        "spore_ep1_content_01.package",
        "spore_ep1_content_02.package",
        "patchdata.package",
        "sporecoop.package",
        "editorsaves.package",
        "graphicscache.package",
        "planets.package",
        "pollination.package",
        "rigblockinfo.package",
        "coop.dll",
        "sporekit.dll",
        "steam_api.dll",
        "steam_api_orig.dll",
        "compathub.dll",
        "sporecoop.compathub",
        "msvcr90.dll",
        "msvcp90.dll",
        "sporeapp.exe",
    };

    for (const char* stock : kExactStockFiles) {
        if (base == stock)
            return true;
    }

    if (ends_with(base, ".package")) {
        if (starts_with(base, "spore_ep1_locale_") && base.size() > 17u + 8u)
            return true;
        if (starts_with(base, "spore_locale_") && base.size() > 13u + 8u)
            return true;
        if (starts_with(base, "graphicscache"))
            return true;
    }

    return false;
}

bool pattern_matches_filename(const char* pattern, const std::string& filename_lower)
{
    if (!pattern || pattern[0] == '\0' || filename_lower.empty())
        return false;

    const std::string pat = to_lower_ascii(pattern);
    if (pat.empty())
        return false;

    const std::string norm = normalize_path_lower(filename_lower);
    if (norm.empty())
        return false;

    // Path-scoped pattern (e.g. "ribosome/plugins/graphics.dll"): match normalized suffix on '/' boundary.
    if (pat.find('/') != std::string::npos) {
        if (norm == pat)
            return true;
        return norm.size() > pat.size() &&
               ends_with(norm, pat) &&
               norm[norm.size() - pat.size() - 1u] == '/';
    }

    const std::string base = extract_basename_lower(norm);
    if (base.empty())
        return false;

    const std::string_view stripped = strip_load_prefixes(base);

    if (pat.find('*') != std::string::npos) {
        return wildcard_match(pat, base) || (!stripped.empty() && wildcard_match(pat, stripped));
    }

    if (pat.size() > 4u && ends_with(pat, ".dll")) {
        return base == pat || (!stripped.empty() && stripped == pat);
    }

    if (base.find(pat) != std::string::npos)
        return true;
    if (!stripped.empty() && stripped.find(pat) != std::string::npos)
        return true;
    return false;
}

MatchSummary evaluate_inventory(const std::vector<DetectedItem>& items)
{
    MatchSummary summary{};
    const std::vector<const ModProfile*> profiles = all_profiles();
    if (profiles.empty() || items.empty())
        return summary;

    // Per-profile deduplicated (normalized_basename, original_trimmed_filename) pairs.
    std::vector<std::vector<std::pair<std::string, std::string>>> per_profile(profiles.size());

    for (const DetectedItem& item : items) {
        const std::string_view trimmed = trim_ascii(item.filename);
        const std::string norm = normalize_path_lower(trimmed);
        const std::string base = extract_basename_lower(norm);
        if (base.empty() || is_vanilla_stock_file(base))
            continue;

        for (size_t i = 0u; i < profiles.size(); ++i) {
            const ModProfile* p = profiles[i];
            if (!p || !p->patterns || p->pattern_count == 0u)
                continue;

            bool matched = false;
            for (uint8_t pi = 0u; pi < p->pattern_count; ++pi) {
                if (pattern_matches_filename(p->patterns[pi], norm)) {
                    matched = true;
                    break;
                }
            }
            if (!matched)
                continue;

            auto& bucket = per_profile[i];
            bool dup = false;
            for (auto& existing : bucket) {
                if (existing.first == base) {
                    if (trimmed < existing.second)
                        existing.second.assign(trimmed);
                    dup = true;
                    break;
                }
            }
            if (!dup)
                bucket.emplace_back(base, std::string(trimmed));
        }
    }

    std::vector<std::string> gameplay_slugs;

    for (size_t i = 0u; i < profiles.size(); ++i) {
        auto& bucket = per_profile[i];
        if (bucket.empty())
            continue;

        std::sort(bucket.begin(), bucket.end(), [](const auto& a, const auto& b) {
            if (a.first != b.first)
                return a.first < b.first;
            return a.second < b.second;
        });

        const ModProfile* p = profiles[i];
        MatchedMod mm{};
        mm.profile = p;
        mm.matched_files.reserve(bucket.size());
        for (auto& entry : bucket)
            mm.matched_files.push_back(std::move(entry.second));

        summary.matched.push_back(std::move(mm));
        summary.active_shims |= p->shim_flags;

        if (p->limits && p->limit_count > 0u) {
            for (uint8_t li = 0u; li < p->limit_count; ++li) {
                const LimitSpec& lim = p->limits[li];
                if (lim.kind < SC_LIMIT_COUNT && lim.cap > summary.effective_limits[lim.kind])
                    summary.effective_limits[lim.kind] = lim.cap;
            }
        }

        switch (p->tier) {
        case SC_MOD_TIER_CLIENT_ONLY:
            ++summary.client_only_count;
            break;
        case SC_MOD_TIER_ASSET_COMPAT:
            ++summary.content_pack_count;
            break;
        case SC_MOD_TIER_GAMEPLAY_SYNC:
            ++summary.gameplay_count;
            if (p->slug && p->slug[0] != '\0')
                gameplay_slugs.emplace_back(p->slug);
            break;
        default:
            break;
        }
    }

    if (!gameplay_slugs.empty()) {
        std::sort(gameplay_slugs.begin(), gameplay_slugs.end());
        gameplay_slugs.erase(std::unique(gameplay_slugs.begin(), gameplay_slugs.end()), gameplay_slugs.end());

        uint64_t h = kFnvOffsetBasis64;
        for (const std::string& slug : gameplay_slugs) {
            h = fnv1a64_bytes(h, slug);
            h = fnv1a64_byte(h, static_cast<uint8_t>('\n'));
        }
        summary.gameplay_digest64 = (h == 0ull) ? 1ull : h;
    }

    return summary;
}

std::string format_active_summary(const MatchSummary& summary, size_t max_names)
{
    const size_t total = summary.matched.size();
    if (total == 0u)
        return "0 mods intercepted (standby)";

    std::string out = std::to_string(total);
    out += (total == 1u) ? " mod intercepted" : " mods intercepted";

    if (max_names == 0u)
        return out;

    const size_t shown = std::min(total, max_names);
    out += ": ";
    for (size_t i = 0u; i < shown; ++i) {
        if (i > 0u)
            out += ", ";
        const ModProfile* p = summary.matched[i].profile;
        if (p && p->display_name && p->display_name[0] != '\0')
            out += p->display_name;
        else if (p && p->slug && p->slug[0] != '\0')
            out += p->slug;
        else
            out += "unknown";
    }

    if (total > shown) {
        out += " (+";
        out += std::to_string(total - shown);
        out += " more)";
    }
    return out;
}

std::string serialize_active_slugs(const MatchSummary& summary)
{
    const std::vector<std::string> slugs = collect_sorted_gameplay_slugs(summary);
    std::string csv;
    for (const std::string& slug : slugs) {
        const size_t needed = (csv.empty() ? 0u : 1u) + slug.size();
        if (csv.size() + needed > kMaxSerializedCsvBytes)
            break;
        if (!csv.empty())
            csv.push_back(',');
        csv += slug;
    }
    return csv;
}

std::vector<std::string> parse_active_slugs(const std::string& csv)
{
    std::vector<std::string> out;
    if (csv.empty())
        return out;

    size_t pos = 0u;
    while (pos <= csv.size() && out.size() < kMaxParsedSlugs) {
        size_t comma = csv.find(',', pos);
        if (comma == std::string::npos)
            comma = csv.size();

        const std::string_view token = trim_ascii(std::string_view(csv).substr(pos, comma - pos));
        if (is_valid_slug(token))
            out.emplace_back(token);

        if (comma == csv.size())
            break;
        pos = comma + 1u;
    }

    std::sort(out.begin(), out.end());
    out.erase(std::unique(out.begin(), out.end()), out.end());
    return out;
}

PeerDiff diff_gameplay_slugs(const MatchSummary& local, const std::vector<std::string>& remote_slugs)
{
    PeerDiff diff{};
    const std::vector<std::string> local_sorted = collect_sorted_gameplay_slugs(local);

    std::vector<std::string> remote_sorted;
    remote_sorted.reserve(std::min(remote_slugs.size(), kMaxParsedSlugs));
    for (const std::string& raw : remote_slugs) {
        if (remote_sorted.size() >= kMaxParsedSlugs)
            break;
        const std::string_view token = trim_ascii(raw);
        if (is_valid_slug(token))
            remote_sorted.emplace_back(token);
    }
    std::sort(remote_sorted.begin(), remote_sorted.end());
    remote_sorted.erase(std::unique(remote_sorted.begin(), remote_sorted.end()), remote_sorted.end());

    std::set_difference(remote_sorted.begin(), remote_sorted.end(),
                        local_sorted.begin(), local_sorted.end(),
                        std::back_inserter(diff.missing_local));

    std::set_difference(local_sorted.begin(), local_sorted.end(),
                        remote_sorted.begin(), remote_sorted.end(),
                        std::back_inserter(diff.missing_remote));

    return diff;
}

} // namespace compathub
