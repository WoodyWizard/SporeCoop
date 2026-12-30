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
    printf("%s (read %zu chars)\n", ok ? "ALL OK" : "FAILED", seen);
    return ok ? 0 : 1;
}
