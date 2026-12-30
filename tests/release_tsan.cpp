// BUG-0077: the setup's release state is written by the check thread and the install job and read
// by the window. Built with ThreadSanitizer (make test-tsan): two writers and a reader on
// upd::ReleaseBox. `release_tsan --old` uses the box without its lock (the old plain global):
// ThreadSanitizer then reports a data race and the run fails.
// BUG-0244: ReleaseBox::merge never replaces a good release with a failed one (a deterministic check
// first; `--old-merge` = the setup's old get-then-set: that check fails), and one thread merges
// alternating failed and good results while the others write and read.
#include <cstdio>
#include <string>
#include <thread>

#include "../installer/setup_logic.h"
#include "../updater/pack.h"

int main(int argc, char** argv)
{
    if (argc > 1 && std::string(argv[1]) == "--old") {
        upd::g_release_lock_fix = false;
        printf("release lock OFF\n");
    }
    if (argc > 1 && std::string(argv[1]) == "--old-merge") {
        upd::g_release_merge_fix = false;
        printf("release merge OFF\n");
    }
    bool merge_ok = true;
    {
        upd::ReleaseBox m;
        upd::ReleaseInfo good, bad;
        good.ok = good.done = true;
        good.rel.version = "0.8.0";
        bad.done = true;
        bad.err = "GitHub not reachable";
        m.set(good);
        // the install job stored a good release, the check thread's own request failed: kept
        bool stored = m.merge(bad);
        merge_ok &= !stored && m.get().ok && m.get().rel.version == "0.8.0";
        m.set(bad);
        merge_ok &= m.merge(good) && m.get().ok; // a good one over a failed one: stored
        // the window: the install job stores a good release while the check thread merges its failure
        upd::ReleaseBox w;
        w.set(bad);
        upd::ReleaseBox::test_between = [](upd::ReleaseBox& b) {
            upd::ReleaseInfo g;
            g.ok = g.done = true;
            g.rel.version = "0.8.1";
            b.set(g);
        };
        w.merge(bad);
        upd::ReleaseBox::test_between = nullptr;
        merge_ok &= w.get().ok && w.get().rel.version == "0.8.1";
        printf("merge: %s\n", merge_ok ? "a good release is never replaced by a failed one" : "FAILED");
    }
    upd::ReleaseBox box;
    auto writer = [&](const char* v) {
        for (int i = 0; i < 20000; i++) {
            upd::ReleaseInfo ri;
            ri.ok = ri.done = true;
            ri.rel.version = v;
            ri.rel.pack_url = std::string("https://github.com/WoodyWizard/SporeCoop/releases/download/v") + v +
                              "/SporeCoop-" + v + ".pack";
            box.set(ri);
        }
    };
    size_t seen = 0;
    std::thread a(writer, "0.8.0.1234567890123456"), b(writer, "0.9.0.6543210987654321");
    std::thread mg([&] {
        for (int i = 0; i < 20000; i++) {
            upd::ReleaseInfo ri;
            ri.done = true;
            ri.ok = i % 2;
            ri.rel.version = ri.ok ? "0.9.0.6543210987654321" : "";
            box.merge(ri);
        }
    });
    std::thread r([&] {
        for (int i = 0; i < 20000; i++)
            seen += box.get().rel.version.size();
    });
    a.join();
    b.join();
    mg.join();
    r.join();
    upd::ReleaseInfo last = box.get();
    bool ok = last.ok && (last.rel.version == "0.8.0.1234567890123456" || last.rel.version == "0.9.0.6543210987654321");
    ok &= merge_ok;
    // BUG-2184: Atom feed parsing and stable default resolution
    {
        bool b2184 = true;
        const std::string web = "https://github.com/WoodyWizard/SporeCoop/releases/latest";
        const std::string xml =
            R"(<?xml version="1.0"?><feed>)"
            R"(<entry><link rel="alternate" href="/WoodyWizard/SporeCoop/releases/tag/v0.9.0-rc1"/></entry>)"
            R"(<entry><link rel="alternate" href="/WoodyWizard/SporeCoop/releases/tag/v0.8.15"/></entry>)"
            R"(</feed>)";
        std::vector<upd::Release> list;
        b2184 &= upd::parse_releases_atom(web, xml, list) && list.size() == 2;
        b2184 &= list[0].version == "0.9.0-rc1" && list[0].prerelease && list[0].unverified_stable;
        b2184 &= list[1].version == "0.8.15" && !list[1].prerelease && list[1].unverified_stable;
        // Redirect failed: keep entries for explicit preview choice, no verified default
        upd::reconcile_atom_releases(list, nullptr);
        b2184 &= upd::default_stable_release(list) == nullptr;
        upd::Release explicit_preview;
        b2184 &= upd::find_release(list, "0.9.0-rc1", explicit_preview) && explicit_preview.prerelease;
        // Redirect succeeded -> v0.8.15: marks 0.9.0-rc1 prerelease and verifies 0.8.15 as default
        upd::Release latest;
        b2184 &= upd::release_from_redirect(web, "/WoodyWizard/SporeCoop/releases/tag/v0.8.15", latest);
        upd::reconcile_atom_releases(list, &latest);
        const upd::Release* def = upd::default_stable_release(list);
        b2184 &= def != nullptr && def->version == "0.8.15" && list[0].prerelease && !list[0].unverified_stable &&
                 !list[1].unverified_stable;
        // API prerelease-only list has no stable default
        std::vector<upd::Release> pre_only;
        const std::string pre_json =
            R"([{"tag_name":"v0.9.0-rc1","draft":false,"prerelease":true,"assets":[)"
            R"({"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0-rc1/SporeCoop-0.9.0-rc1.pack"},)"
            R"({"browser_download_url":"https://github.com/WoodyWizard/SporeCoop/releases/download/v0.9.0-rc1/SHA256SUMS.txt"}]}])";
        b2184 &= upd::parse_releases(pre_json, pre_only) && pre_only.size() == 1 &&
                 upd::default_stable_release(pre_only) == nullptr;
        printf("BUG-2184 atom/default: %s\n", b2184 ? "ok" : "FAILED");
        ok &= b2184;
    }
    // BUG-2179: deterministic local pack matching regardless of enumeration order
    {
        bool b2179 = true;
        std::vector<std::string> fwd = {"SporeCoop-0.8.13.pack", "SporeCoop-0.8.15.pack"};
        std::vector<std::string> rev = {"SporeCoop-0.8.15.pack", "SporeCoop-0.8.13.pack"};
        auto mf = upd::match_pack_names(fwd, "0.8.13");
        auto mr = upd::match_pack_names(rev, "v0.8.13");
        b2179 &= mf.size() == 1 && mf[0] == "SporeCoop-0.8.13.pack";
        b2179 &= mr.size() == 1 && mr[0] == "SporeCoop-0.8.13.pack";
        b2179 &= upd::match_pack_names(rev, "0.8.14").empty();
        // Exact filename match beats canonical-numeric alias in either input order
        std::vector<std::string> dup_a = {"SporeCoop-0.8.13.0.pack", "SporeCoop-0.8.13.pack"};
        std::vector<std::string> dup_b = {"SporeCoop-0.8.13.pack", "SporeCoop-0.8.13.0.pack"};
        auto da = upd::match_pack_names(dup_a, "0.8.13");
        auto db = upd::match_pack_names(dup_b, "0.8.13");
        b2179 &= da.size() == 2 && da[0] == "SporeCoop-0.8.13.pack" && da == db;
        // Prerelease does not match final release
        b2179 &= upd::version_matches("0.9.0-rc1", "v0.9.0-RC1");
        b2179 &= !upd::version_matches("0.9.0-rc1", "0.9.0") && !upd::version_matches("0.9.0", "0.9.0-rc1");
        auto sorted = upd::sort_pack_names_desc({"SporeCoop-0.8.13.pack", "SporeCoop-0.8.15.pack", "SporeCoop-0.8.14.pack"});
        b2179 &= sorted.size() == 3 && sorted[0] == "SporeCoop-0.8.15.pack" && sorted[2] == "SporeCoop-0.8.13.pack";
        printf("BUG-2179 pack matching: %s\n", b2179 ? "ok" : "FAILED");
        ok &= b2179;
    }
    // BUG-2180 + BUG-2184 GUI picker state: retain explicit /version across async list load, block unavailable/unverified
    {
        bool b2180 = true;
        // 1. /version:0.8.15 with local 0.8.13 beside Setup (and control without local file)
        for (bool has_local : {false, true}) {
            inst::VersionPickerState st;
            inst::seed_picker_version(st, "0.8.15", false);
            std::vector<std::string> locals = has_local ? std::vector<std::string>{"0.8.13"} : std::vector<std::string>{};
            upd::ReleaseInfo pending;
            inst::rebuild_version_picker(st, pending, locals, "", true);
            b2180 &= st.explicit_waiting && !st.explicit_unavailable && !st.needs_explicit_choice;
            b2180 &= st.effective_version == "0.8.15";
            // Submitting BEFORE list completion must target 0.8.15 (never provisional 0.8.13)
            std::wstring p_before;
            std::string v_before, reason;
            b2180 &= inst::build_gui_install_options("", st, true, p_before, v_before, reason) && v_before == "0.8.15";
            // Release list arrives containing 0.8.15
            upd::ReleaseInfo ready;
            ready.done = ready.ok = true;
            ready.rel.version = "0.8.15";
            ready.releases.push_back(ready.rel);
            inst::rebuild_version_picker(st, ready, locals, "", true);
            b2180 &= !st.explicit_waiting && !st.explicit_unavailable && !st.needs_explicit_choice;
            b2180 &= st.effective_version == "0.8.15";
            b2180 &= st.items[(size_t)st.selected_index].version == "0.8.15";
            std::wstring p_after;
            std::string v_after;
            b2180 &= inst::build_gui_install_options("", st, true, p_after, v_after, reason) && v_after == "0.8.15";
            // Elevation restart forwards 0.8.15
            b2180 &= inst::picker_forward_version(st) == "0.8.15";
        }
        // 2. /version:0.8.15 unavailable after list completion with local 0.8.13 present -> blocked until explicit pick
        {
            inst::VersionPickerState st;
            inst::seed_picker_version(st, "0.8.15", false);
            std::vector<std::string> locals = {"0.8.13"};
            upd::ReleaseInfo missing;
            missing.done = missing.ok = true;
            missing.rel.version = "0.8.14";
            missing.releases.push_back(missing.rel);
            inst::rebuild_version_picker(st, missing, locals, "", true);
            b2180 &= st.explicit_unavailable && st.needs_explicit_choice && st.effective_version.empty();
            b2180 &= !st.items.empty() && st.items[0].unavailable && !st.items[0].selectable;
            b2180 &= inst::picker_has_selectable_items(st);
            std::wstring p;
            std::string v, reason;
            b2180 &= !inst::build_gui_install_options("", st, true, p, v, reason) && !reason.empty();
            // Selecting the unavailable banner keeps install blocked
            b2180 &= !inst::select_picker_index(st, 0) && st.needs_explicit_choice;
            // Explicitly choosing local 0.8.13 unlocks install for 0.8.13
            int idx_13 = -1;
            for (size_t i = 0; i < st.items.size(); i++)
                if (st.items[i].selectable && st.items[i].version == "0.8.13")
                    idx_13 = (int)i;
            b2180 &= idx_13 >= 0 && inst::select_picker_index(st, idx_13);
            inst::rebuild_version_picker(st, missing, locals, "", true);
            b2180 &= !st.explicit_unavailable && !st.needs_explicit_choice && st.effective_version == "0.8.13";
            b2180 &= inst::build_gui_install_options("", st, true, p, v, reason) && v == "0.8.13";
        }
        // 3. BUG-2184 GUI picker: unverified Atom feed (no local pack, no /version:) blocks auto-select of preview
        {
            inst::VersionPickerState st;
            upd::ReleaseInfo unv;
            unv.done = true;
            unv.ok = false;
            upd::Release rc, stable;
            rc.version = "0.9.0-rc1";
            rc.prerelease = rc.unverified_stable = true;
            stable.version = "0.8.15";
            stable.unverified_stable = true;
            unv.releases = {rc, stable};
            inst::rebuild_version_picker(st, unv, {}, "", true);
            b2180 &= st.needs_explicit_choice && st.effective_version.empty() && inst::picker_has_selectable_items(st);
            std::wstring p;
            std::string v, reason;
            b2180 &= !inst::build_gui_install_options("", st, true, p, v, reason);
            // User explicitly chooses preview 0.9.0-rc1 -> allowed
            b2180 &= inst::select_picker_index(st, 1) && st.effective_version == "0.9.0-rc1" && !st.needs_explicit_choice;
            b2180 &= inst::build_gui_install_options("", st, true, p, v, reason) && v == "0.9.0-rc1";
        }
        printf("BUG-2180 picker state: %s\n", b2180 ? "ok" : "FAILED");
        ok &= b2180;
    }
    // BUG-2183: downgrade confirmation stays bound to original job's root, exact target and installed version
    {
        bool b2183 = true;
        // 1. Local 0.8.13 confirmed over 0.8.15 while WM_INFO refreshes picker to 0.8.14
        inst::VersionPickerState picker;
        upd::ReleaseInfo before_info;
        inst::rebuild_version_picker(picker, before_info, {"0.8.13"}, "", true);
        b2183 &= picker.effective_version == "0.8.13";
        inst::DowngradeConfirmation conf;
        conf.root = L"C:\\Games\\Spore";
        conf.orig_opt.version = picker.effective_version;
        conf.target.version = "0.8.13";
        conf.target.installed = "0.8.15";
        conf.target.pack_path = L"C:\\Setup\\SporeCoop-0.8.13.pack";
        // Async WM_INFO refreshes picker to 0.8.14
        upd::ReleaseInfo refresh;
        refresh.done = refresh.ok = true;
        refresh.rel.version = "0.8.14";
        refresh.releases.push_back(refresh.rel);
        inst::rebuild_version_picker(picker, refresh, {"0.8.13"}, "", true);
        b2183 &= picker.effective_version == "0.8.14";
        inst::DowngradeOptions retry;
        std::string reason;
        b2183 &= inst::prepare_downgrade_retry(conf, L"c:/Games/Spore\\", "0.8.15", retry, reason) ==
                 inst::DowngradeRetryAction::Proceed;
        b2183 &= retry.downgrade && retry.version == "0.8.13" && retry.pack == L"C:\\Setup\\SporeCoop-0.8.13.pack" &&
                 retry.expected_version == "0.8.13" && retry.expected_installed == "0.8.15" &&
                 !retry.has_pinned_release;
        // 2. Remote release 0.8.13 stays pinned even after list refreshes to 0.8.14
        inst::DowngradeConfirmation remote_conf;
        remote_conf.root = L"C:\\Games\\Spore";
        remote_conf.target.version = "0.8.13";
        remote_conf.target.installed = "0.8.15";
        remote_conf.target.has_release = true;
        remote_conf.target.release.version = "0.8.13";
        remote_conf.target.release.tag = "v0.8.13";
        b2183 &= inst::prepare_downgrade_retry(remote_conf, L"C:\\Games\\Spore", "0.8.15", retry, reason) ==
                 inst::DowngradeRetryAction::Proceed;
        b2183 &= retry.has_pinned_release && retry.pinned_release.version == "0.8.13" && retry.pack.empty();
        // 3. Root changed during confirmation -> Cancel
        b2183 &= inst::prepare_downgrade_retry(conf, L"D:\\Other\\Spore", "0.8.15", retry, reason) ==
                 inst::DowngradeRetryAction::Cancel && !reason.empty();
        // 4. Installed version changed to 0.8.16 (still newer than 0.8.13) -> Reconfirm
        b2183 &= inst::prepare_downgrade_retry(conf, L"C:\\Games\\Spore", "0.8.16", retry, reason) ==
                 inst::DowngradeRetryAction::Reconfirm;
        // 5. Installed version changed to 0.8.12 or uninstalled -> Cancel
        b2183 &= inst::prepare_downgrade_retry(conf, L"C:\\Games\\Spore", "0.8.12", retry, reason) ==
                 inst::DowngradeRetryAction::Cancel;
        b2183 &= inst::prepare_downgrade_retry(conf, L"C:\\Games\\Spore", "", retry, reason) ==
                 inst::DowngradeRetryAction::Cancel;
        printf("BUG-2183 downgrade binding: %s\n", b2183 ? "ok" : "FAILED");
        ok &= b2183;
    }
    printf("%s (read %zu chars)\n", ok ? "ALL OK" : "FAILED", seen);
    return ok ? 0 : 1;
}
