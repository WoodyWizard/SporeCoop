// Portable setup UI version-selection logic shared by installer/setup.cpp, host TSan tests
// (tests/release_tsan.cpp), and Windows tests (tests/win_tests.cpp).
#pragma once

#include <string>
#include <vector>

#include "../updater/pack.h"

namespace inst {

struct VersionPickerItem {
    std::string label;
    std::string version;      // empty for non-selectable placeholders or unavailable notices
    bool selectable = true;   // true when the entry represents an actual installable version
    bool unavailable = false; // true when an explicit requested version is missing after lookup
};

struct VersionPickerState {
    // Explicit requested version from /version: CLI arg (or elevation restart) or user dropdown pick.
    // Never overwritten by provisional local fallback entries during async release list loading (BUG-2180).
    std::string explicit_version;
    bool has_explicit = false;
    bool explicit_from_user_pick = false;

    std::vector<VersionPickerItem> items;
    int selected_index = 0;

    // Effective version to install when allowed (empty when unavailable / waiting on user choice / offline)
    std::string effective_version;
    bool explicit_waiting = false;      // explicit_version not local, still waiting for GitHub list (!ri.done)
    bool explicit_unavailable = false;  // explicit_version not local and absent from completed release list (ri.done)
    bool needs_explicit_choice = false; // install stays blocked until user chooses an available version
};

inline std::string normalize_version_arg(std::string v)
{
    if (!v.empty() && (v[0] == 'v' || v[0] == 'V'))
        v.erase(0, 1);
    return v;
}

inline void seed_picker_version(VersionPickerState& st, const std::string& cli_version, bool has_explicit_pack)
{
    st = VersionPickerState{};
    if (has_explicit_pack)
        return; // explicit /pack: keeps priority unless the user actively picks another version in the GUI
    std::string norm = normalize_version_arg(cli_version);
    if (!norm.empty()) {
        st.explicit_version = norm;
        st.has_explicit = true;
        st.explicit_from_user_pick = false;
    }
}

inline bool picker_has_selectable_items(const VersionPickerState& st)
{
    for (const auto& it : st.items)
        if (it.selectable && !it.version.empty())
            return true;
    return false;
}

inline bool select_picker_index(VersionPickerState& st, int index)
{
    if (index < 0 || (size_t)index >= st.items.size())
        return false;
    const auto& item = st.items[(size_t)index];
    st.selected_index = index;
    if (!item.selectable || item.version.empty()) {
        st.effective_version.clear();
        if (st.explicit_unavailable || item.unavailable)
            st.needs_explicit_choice = true;
        return false;
    }
    st.explicit_version = normalize_version_arg(item.version);
    st.has_explicit = !st.explicit_version.empty();
    st.explicit_from_user_pick = st.has_explicit;
    st.effective_version = item.version;
    st.explicit_waiting = false;
    st.explicit_unavailable = false;
    st.needs_explicit_choice = false;
    return true;
}

inline std::string picker_forward_version(const VersionPickerState& st)
{
    if (st.has_explicit && !st.explicit_version.empty())
        return st.explicit_version;
    return st.effective_version;
}

inline void rebuild_version_picker(VersionPickerState& st, const upd::ReleaseInfo& ri,
                                   const std::vector<std::string>& local_versions,
                                   const std::string& explicit_pack_ver, bool version_pick_enabled)
{
    st.items.clear();
    st.selected_index = 0;
    st.effective_version.clear();
    st.explicit_waiting = false;
    st.explicit_unavailable = false;
    st.needs_explicit_choice = false;
    if (!version_pick_enabled)
        return;

    std::vector<std::string> all_local;
    auto add_local_unique = [&](const std::string& v) {
        if (v.empty())
            return;
        for (const auto& x : all_local)
            if (upd::version_matches(x, v))
                return;
        all_local.push_back(v);
    };
    add_local_unique(explicit_pack_ver);
    for (const auto& lv : local_versions)
        add_local_unique(lv);

    auto has_local = [&](const std::string& v) {
        for (const auto& lv : all_local)
            if (upd::version_matches(lv, v))
                return true;
        return false;
    };

    std::vector<upd::Release> list = ri.releases;
    if (list.empty() && ri.ok)
        list.push_back(ri.rel);
    for (const auto& r : list) {
        std::string label = "SporeCoop " + r.version;
        if (ri.ok && upd::version_matches(r.version, ri.rel.version))
            label += " (latest)";
        else if (r.prerelease)
            label += " (prerelease)";
        if (has_local(r.version))
            label += " [local file]";
        st.items.push_back({label, r.version, true, false});
    }

    std::vector<VersionPickerItem> local_only;
    for (const auto& lv : all_local) {
        bool listed = false;
        for (const auto& it : st.items)
            if (upd::version_matches(it.version, lv)) {
                listed = true;
                break;
            }
        if (!listed)
            local_only.push_back({"SporeCoop " + lv + " (local file)", lv, true, false});
    }
    if (!local_only.empty())
        st.items.insert(st.items.begin(), local_only.begin(), local_only.end());

    auto find_selectable = [&](const std::string& want) -> int {
        if (want.empty())
            return -1;
        for (size_t i = 0; i < st.items.size(); i++)
            if (st.items[i].selectable && upd::version_matches(st.items[i].version, want))
                return (int)i;
        return -1;
    };

    // BUG-2180: keep explicit requested version independent of provisional local fallback entries
    if (st.has_explicit && !st.explicit_version.empty()) {
        int sel = find_selectable(st.explicit_version);
        if (sel >= 0) {
            st.selected_index = sel;
            st.effective_version = st.items[(size_t)sel].version;
            return;
        }
        if (!ri.done) {
            st.items.insert(st.items.begin(), {"SporeCoop " + st.explicit_version + " (checking GitHub...)",
                                               st.explicit_version, false, false});
            st.selected_index = 0;
            st.effective_version = st.explicit_version;
            st.explicit_waiting = true;
            return;
        }
        std::string msg = st.items.empty()
                              ? "SporeCoop " + st.explicit_version + " (unavailable)"
                              : "SporeCoop " + st.explicit_version + " (unavailable - choose another version)";
        st.items.insert(st.items.begin(), {msg, "", false, true});
        st.selected_index = 0;
        st.effective_version.clear();
        st.explicit_unavailable = true;
        st.needs_explicit_choice = true;
        return;
    }

    if (st.items.empty()) {
        st.items.push_back({ri.done ? "No versions available (offline)" : "Checking GitHub...", "", false, false});
        st.selected_index = 0;
        return;
    }

    int sel = -1;
    if (!explicit_pack_ver.empty())
        sel = find_selectable(explicit_pack_ver);
    std::string newest_local = all_local.empty() ? std::string() : all_local[0];
    if (sel < 0 && !newest_local.empty() && (!ri.ok || upd::compare_versions(newest_local, ri.rel.version) >= 0))
        sel = find_selectable(newest_local);
    if (sel < 0 && ri.ok)
        sel = find_selectable(ri.rel.version);
    if (sel < 0 && !ri.ok && !list.empty()) {
        // BUG-2184: remote releases are listed, but no verified stable default is known: do not auto-select list[0]
        st.items.insert(st.items.begin(), {"Choose a version (latest stable unknown)", "", false, false});
        st.selected_index = 0;
        st.effective_version.clear();
        st.needs_explicit_choice = true;
        return;
    }
    if (sel < 0)
        sel = 0;
    st.selected_index = sel;
    if (st.items[(size_t)sel].selectable)
        st.effective_version = st.items[(size_t)sel].version;
}

inline bool build_gui_install_options(const std::string& explicit_pack_ver, const VersionPickerState& st,
                                      bool version_pick_enabled, std::wstring& opt_pack, std::string& opt_version,
                                      std::string& block_reason)
{
    block_reason.clear();
    if (!version_pick_enabled)
        return true;
    if (st.needs_explicit_choice) {
        if (st.explicit_unavailable && !st.explicit_version.empty())
            block_reason = "SporeCoop " + st.explicit_version +
                           " is not available. Choose an available version from the list.";
        else
            block_reason = "Choose a version from the list before installing.";
        return false;
    }
    if (!st.effective_version.empty()) {
        // BUG-1766: honor explicit /pack: unless the user explicitly picked a different version in the dropdown
        if (!opt_pack.empty() && st.explicit_from_user_pick && !explicit_pack_ver.empty() &&
            !upd::version_matches(st.effective_version, explicit_pack_ver)) {
            opt_pack.clear();
            opt_version = st.effective_version;
        } else if (opt_pack.empty()) {
            opt_version = st.effective_version;
        }
    }
    return true;
}

// BUG-2183: immutable target resolved by do_install when returning Result::Older, so downgrade
// confirmation and retry remain bound to the exact version, pack/release, and installed version.
struct ResolvedTarget {
    std::string version;
    std::string installed;
    std::wstring pack_path;
    bool has_release = false;
    upd::Release release;
};

struct DowngradeOptions {
    std::wstring pack;
    std::string version;
    bool downgrade = false;
    std::string expected_version;
    std::string expected_installed;
    bool has_pinned_release = false;
    upd::Release pinned_release;
};

struct DowngradeConfirmation {
    std::wstring root;
    DowngradeOptions orig_opt;
    ResolvedTarget target;
};

enum class DowngradeRetryAction {
    Proceed,   // root and installed version still match: retry with exact pinned target
    Reconfirm, // installed version changed and target is still older: ask again with fresh installed version
    Cancel,    // root changed, target invalid, or installed version no longer older: abort safely
};

inline bool same_root_path(std::wstring a, std::wstring b)
{
    auto norm = [](std::wstring s) {
        for (wchar_t& c : s) {
            if (c == L'/')
                c = L'\\';
            else if (c >= L'A' && c <= L'Z')
                c = (wchar_t)(c + (L'a' - L'A'));
        }
        while (s.size() > 3 && s.back() == L'\\')
            s.pop_back();
        return s;
    };
    return norm(std::move(a)) == norm(std::move(b));
}

inline DowngradeRetryAction prepare_downgrade_retry(const DowngradeConfirmation& conf,
                                                    const std::wstring& current_root,
                                                    const std::string& current_installed,
                                                    DowngradeOptions& retry_opt, std::string& reason)
{
    reason.clear();
    retry_opt = conf.orig_opt;
    if (conf.root.empty() || conf.target.version.empty()) {
        reason = "The downgrade target is no longer valid: nothing changed.";
        return DowngradeRetryAction::Cancel;
    }
    if (!same_root_path(current_root, conf.root)) {
        reason = "The game folder changed during confirmation: nothing changed. Press Install again to confirm.";
        return DowngradeRetryAction::Cancel;
    }
    bool inst_matches = (current_installed.empty() && conf.target.installed.empty()) ||
                        (!current_installed.empty() && !conf.target.installed.empty() &&
                         upd::version_matches(current_installed, conf.target.installed));
    if (!inst_matches) {
        if (!current_installed.empty() && upd::compare_versions(conf.target.version, current_installed) < 0) {
            reason = "The installed SporeCoop version changed to " + current_installed + ".";
            return DowngradeRetryAction::Reconfirm;
        }
        reason = "The installed SporeCoop version changed during confirmation: nothing changed. Press Install again.";
        return DowngradeRetryAction::Cancel;
    }
    retry_opt.downgrade = true;
    retry_opt.version = conf.target.version;
    retry_opt.expected_version = conf.target.version;
    retry_opt.expected_installed = conf.target.installed;
    if (!conf.target.pack_path.empty()) {
        retry_opt.pack = conf.target.pack_path;
        retry_opt.has_pinned_release = false;
        retry_opt.pinned_release = upd::Release{};
    } else if (conf.target.has_release) {
        retry_opt.pack.clear();
        retry_opt.has_pinned_release = true;
        retry_opt.pinned_release = conf.target.release;
    } else {
        retry_opt.has_pinned_release = false;
        retry_opt.pinned_release = upd::Release{};
    }
    return DowngradeRetryAction::Proceed;
}

} // namespace inst
