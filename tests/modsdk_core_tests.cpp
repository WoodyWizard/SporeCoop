// Native Linux ASan/UBSan unit tests for SporeCoop Modding SDK core engine and Family 11 wire protocol:
//   - CAP_MODS (256) & 16-byte ModHandshakeDigest in Hello / Welcome + 0.8.18 backward compatibility
//   - wire::mods codecs (MSG_MOD_MANIFEST 83, MSG_MOD_NET 84, MSG_MOD_SYNC 85) + fuzz / bounds checks
//   - mod.json and Spore ModAPI ModInfo.xml parsers
//   - Deterministic topological sort (dependencies, load_after, load_before, cycles, version checks, claims conflicts)
//   - 3-tier classifier (13 stock packages, BP1, BP2_Data, custom .package, Ribosome, SporeModAPI, SporeModLoader, RTSSHooks)
//   - DBPF smart cosmetic-vs-gameplay TGI split + post-init UPE PropertyList audit hashing
//   - Peer compatibility diff engine across Warn / Strict / Allow policies + Discord clipboard formatter
//   - Per-mod + per-peer ModNetLimiter token-bucket rate limiter
//   - Canonical FNV-1a mod_id_hash and pstore-validated store_feature_name
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

#include "model_paint.h"
#include "modsdk_types.h"
#include "net/compat.h"
#include "net/connection.h"
#include "net/dbpf.h"
#include "net/manifest.h"
#include "net/protocol.h"
#include "net/utf8.h"
#include "net/wire/mods.h"

static int g_fail = 0;
#define CHECK(c)                                                  \
    do {                                                          \
        if (!(c)) {                                               \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            g_fail++;                                             \
        }                                                         \
    } while (0)

// Authentic 0.8.18 Hello/Welcome readers (pre-CAP_MODS): verify trailing CAP_MODS bytes are ignored cleanly.
struct Hello0818 {
    uint16_t proto = 0;
    uint32_t build = 0;
    std::string name;
    uint32_t caps = 0;
    bool has_token = false;
    uint64_t token = 0;
    std::string version;
    bool has_families = false;
    std::vector<net::FamilyRev> families;
    bool has_join_proof = false;
    std::string join_proof;
    bool has_resume_receipt = false;
    uint64_t resume_receipt = 0;

    bool read(net::Reader& r)
    {
        proto = r.u16();
        build = r.u32();
        name = r.str8();
        if (!r.ok())
            return false;
        caps = r.left() >= 4 ? r.u32() : 0;
        if ((caps & net::CAP_TOKEN) && r.left() >= 8) {
            r.raw(&token, 8);
            has_token = true;
        }
        bool at_families = !(caps & net::CAP_VERSION);
        if ((caps & net::CAP_VERSION) && r.left() >= 1) {
            net::Reader v = r;
            std::string s = v.str8();
            if (v.ok()) {
                version = s;
                r = v;
                at_families = true;
            }
        }
        has_families = at_families && (caps & net::CAP_FAMILIES) && net::read_families(r, families);
        bool at_proof = (caps & net::CAP_FAMILIES) ? has_families : at_families;
        if (at_proof && (caps & net::CAP_JOIN_PROOF) && r.left() >= 1) {
            net::Reader v = r;
            std::string s = v.str8();
            if (v.ok()) {
                join_proof = std::move(s);
                r = v;
                has_join_proof = true;
            }
        }
        bool at_resume = (caps & net::CAP_JOIN_PROOF) ? has_join_proof : at_proof;
        if (at_resume && !(caps & 0x20u) && (caps & net::CAP_RESUME_WORLD) && r.left() >= 8) {
            r.raw(&resume_receipt, 8);
            has_resume_receipt = true;
        }
        return true;
    }
};

struct Welcome0818 {
    uint8_t your_id = 0;
    uint32_t world = 0;
    std::vector<net::PlayerInfo> players;
    uint32_t caps = 0;
    std::string host_version;
    bool has_families = false;
    std::vector<net::FamilyRev> families;

    bool read(net::Reader& r)
    {
        your_id = r.u8();
        world = r.u32();
        uint8_t n = r.u8();
        players.clear();
        for (int i = 0; i < n && r.ok(); i++) {
            net::PlayerInfo p;
            p.id = r.u8();
            p.name = r.str8();
            players.push_back(p);
        }
        if (!r.ok())
            return false;
        caps = r.left() >= 4 ? r.u32() & ~((uint32_t)net::CAP_TOKEN | net::CAP_JOIN_PROOF | net::CAP_RESUME_WORLD) : 0;
        bool at_families = !(caps & net::CAP_VERSION);
        if ((caps & net::CAP_VERSION) && r.left() >= 1) {
            net::Reader v = r;
            std::string hv = v.str8();
            int cnt = v.u8();
            for (int i = 0; i < cnt && v.ok(); i++) {
                (void)v.u8();
                (void)v.str8();
            }
            if (v.ok()) {
                r = v;
                host_version = hv;
                at_families = true;
            }
        }
        has_families = at_families && (caps & net::CAP_FAMILIES) && net::read_families(r, families);
        return true;
    }
};

static void test_cap_mods_handshake()
{
    printf("CAP_MODS handshake digest & 0.8.18 backward compatibility\n");
    // Protocol version and bit positions must remain exact.
    CHECK(net::kProtoVersion == 7);
    CHECK(net::CAP_SEQ32 == 128);
    CHECK(net::CAP_MODS == 256);
    CHECK((net::kMyCaps & 0x20u) == 0);
    CHECK((net::kMyCaps & net::CAP_MODS) == 0);

    // ModHandshakeDigest exact 16-byte wire format & validation.
    {
        net::ModHandshakeDigest d;
        d.mod_proto_ver = 1;
        d.policy_flags = (uint16_t)modsdk::MismatchPolicy::Strict;
        d.required_count = 7;
        d.optional_count = 14;
        d.required_set_hash = 0xDEADBEEFCAFEBABEull;
        net::Writer w;
        d.write(w);
        CHECK(w.size() == net::ModHandshakeDigest::kWireSize);
        CHECK(w.size() == 16);

        net::Reader r(w.data.data(), w.size());
        net::ModHandshakeDigest got;
        CHECK(got.read(r) && got == d && r.left() == 0);

        // Truncated digest fails cleanly.
        for (size_t cut = 0; cut < w.size(); cut++) {
            net::Reader rc(w.data.data(), cut);
            net::ModHandshakeDigest bad;
            CHECK(!bad.read(rc));
        }

        // mod_proto_ver == 0 is rejected.
        net::ModHandshakeDigest z;
        z.mod_proto_ver = 0;
        net::Writer wz;
        z.write(wz);
        net::Reader rz(wz.data.data(), wz.size());
        net::ModHandshakeDigest gotz;
        CHECK(!gotz.read(rz));
    }

    // Hello round-trip with CAP_MODS (both via has_mods and via caps |= CAP_MODS) + 0.8.18 peer compat.
    {
        net::Hello h;
        h.build = 0xDC04AEE5u;
        h.name = "Modder1";
        h.has_token = true;
        h.token = 0x1122334455667788ull;
        h.version = "coop 0.9.0, SporeKit 0.9.0, GOG 2024 dc04aee5";
        h.families = net::compat::my_families();
        h.has_join_proof = true;
        h.join_proof = "0123456789abcdef";
        h.has_resume_receipt = true;
        h.resume_receipt = 0x8877665544332211ull;
        h.has_mods = true;
        h.mods = {1, 1, 3, 5, 0xA1B2C3D4E5F60718ull};

        net::Writer w;
        h.write(w);
        CHECK(w.size() < net::Connection::kMaxSingle); // must fit single UDP packet (< 1163 B)

        net::Reader r(w.data.data(), w.size());
        net::Hello g;
        CHECK(g.read(r) && r.left() == 0);
        CHECK((g.caps & net::CAP_MODS) != 0 && (g.caps & net::CAP_SEQ32) != 0);
        CHECK(g.has_mods && g.mods == h.mods);
        CHECK(g.has_token && g.token == h.token);
        CHECK(g.has_join_proof && g.join_proof == h.join_proof);
        CHECK(g.has_resume_receipt && g.resume_receipt == h.resume_receipt);
        CHECK(g.has_families && g.families == h.families);

        // Authentic 0.8.18 reader ignores CAP_MODS and reads all 0.8.18 fields identically!
        net::Reader r18(w.data.data(), w.size());
        Hello0818 old_h;
        CHECK(old_h.read(r18));
        CHECK(old_h.name == h.name && old_h.version == h.version && old_h.token == h.token);
        CHECK(old_h.has_families && old_h.families == h.families);
        CHECK(old_h.has_join_proof && old_h.join_proof == h.join_proof);
        CHECK(old_h.has_resume_receipt && old_h.resume_receipt == h.resume_receipt);
        CHECK(r18.left() == 16); // exactly the 16-byte ModHandshakeDigest left unconsumed

        // Truncated CAP_MODS trailer still leaves Hello readable with has_mods == false.
        for (size_t cut = 1; cut < 16; cut++) {
            net::Reader rc(w.data.data(), w.size() - cut);
            net::Hello gc;
            CHECK(gc.read(rc) && !gc.has_mods && gc.name == h.name && gc.has_resume_receipt);
        }

        // Legacy 0.8.18 Hello (no CAP_MODS) reads cleanly with has_mods == false.
        net::Hello leg = h;
        leg.has_mods = false;
        leg.caps &= ~(uint32_t)net::CAP_MODS;
        net::Writer wl;
        leg.write(wl);
        CHECK(wl.size() + 16 == w.size());
        net::Reader rl(wl.data.data(), wl.size());
        net::Hello gl;
        CHECK(gl.read(rl) && !gl.has_mods && (gl.caps & net::CAP_MODS) == 0 && gl.has_resume_receipt);

        // Setting caps |= CAP_MODS without has_mods strips CAP_MODS on write (matches CAP_TOKEN/JOIN_PROOF/RESUME_WORLD).
        net::Hello via_cap = leg;
        via_cap.caps |= net::CAP_MODS;
        via_cap.mods = h.mods;
        net::Writer wvc;
        via_cap.write(wvc);
        CHECK(wvc.data == wl.data);

        // Bit 0x20 reserved (Lineages): prevents reading CAP_MODS past unknown payload.
        net::Hello fork_h = h;
        fork_h.caps |= 0x20u;
        net::Writer wf;
        fork_h.write(wf);
        net::Reader rf(wf.data.data(), wf.size());
        net::Hello gf;
        CHECK(gf.read(rf) && !gf.has_mods && !gf.has_resume_receipt);
    }

    // Welcome round-trip with CAP_MODS + 0.8.18 backward compatibility.
    {
        net::Welcome wl;
        wl.your_id = 2;
        wl.world = 0xCAFEBABEu;
        wl.players = {{0, "Host", "coop 0.9.0"}, {2, "Guest", "coop 0.9.0"}};
        wl.host_version = "coop 0.9.0";
        wl.families = net::compat::my_families();
        wl.has_mods = true;
        wl.mods = {1, 0, 2, 4, 0x123456789ABCDEF0ull};

        net::Writer w;
        wl.write(w);
        CHECK(w.size() < net::Connection::kMaxSingle);

        net::Reader r(w.data.data(), w.size());
        net::Welcome got;
        CHECK(got.read(r) && r.left() == 0);
        CHECK((got.caps & net::CAP_MODS) != 0 && got.has_mods && got.mods == wl.mods);
        CHECK(got.has_families && got.families == wl.families);

        // Authentic 0.8.18 Welcome reader ignores CAP_MODS cleanly.
        net::Reader r18(w.data.data(), w.size());
        Welcome0818 old_w;
        CHECK(old_w.read(r18));
        CHECK(old_w.your_id == 2 && old_w.world == 0xCAFEBABEu && old_w.has_families && old_w.families == wl.families);
        CHECK(r18.left() == 16);

        // Legacy 0.8.18 Welcome (no CAP_MODS) reads cleanly with has_mods == false.
        net::Welcome leg = wl;
        leg.has_mods = false;
        leg.caps &= ~(uint32_t)net::CAP_MODS;
        net::Writer wleg;
        leg.write(wleg);
        CHECK(wleg.size() + 16 == w.size());
        net::Reader rl(wleg.data.data(), wleg.size());
        net::Welcome gl;
        CHECK(gl.read(rl) && !gl.has_mods && (gl.caps & net::CAP_MODS) == 0);

        // Truncated CAP_MODS in Welcome still leaves Welcome readable.
        for (size_t cut = 1; cut < 16; cut++) {
            net::Reader rc(w.data.data(), w.size() - cut);
            net::Welcome gc;
            CHECK(gc.read(rc) && !gc.has_mods && gc.your_id == 2 && gc.has_families);
        }
    }

    // Verify manifest/family registration for Family 11 (mods 1.1) and MSG 83..86.
    {
        CHECK((uint8_t)net::Family::mods == 11);
        const net::FamilyInfo* fi = net::family_info(11);
        CHECK(fi != nullptr && std::string(fi->name) == "mods" && fi->rev == 1 && fi->minor == 1 &&
              (fi->stages & net::STAGE_ALWAYS) != 0);
        CHECK(net::MSG_MOD_MANIFEST == 83 && net::dispatch_route(83, true) == net::Route::ModManifest &&
              net::dispatch_route(83, false) == net::Route::ModManifest);
        CHECK(net::MSG_MOD_NET == 84 && net::dispatch_route(84, true) == net::Route::ModNet &&
              net::dispatch_route(84, false) == net::Route::ModNet);
        CHECK(net::MSG_MOD_SYNC == 85 && net::dispatch_route(85, true) == net::Route::ModSync &&
              net::dispatch_route(85, false) == net::Route::ModSync);
        CHECK(net::MSG_MOD_BLOB == 86 && net::dispatch_route(86, true) == net::Route::ModBlob &&
              net::dispatch_route(86, false) == net::Route::ModBlob);
        // Legacy 0.8.18 peer (10 families, no Family 11) and mods 1.0 peer both have zero conflict with mods 1.1!
        auto mine = net::compat::my_families();
        auto legacy = net::compat::base_families();
        CHECK(!net::compat::conflict(mine, legacy, true, 0x1654C01, true).any);
        CHECK(!net::compat::conflict(mine, {}, false, 0x1654C01, true).any);
        auto v10 = mine;
        for (auto& f : v10)
            if (f.family == (uint8_t)net::Family::mods)
                f.minor = 0;
        CHECK(!net::compat::conflict(mine, v10, true, 0x1654C01, true).any);
    }
}

static void test_wire_mods_codecs_and_fuzz()
{
    printf("wire::mods codecs (MSG_MOD_MANIFEST, MSG_MOD_NET, MSG_MOD_SYNC) + fuzz bounds\n");
    using namespace wire::mods;

    // 1. MSG_MOD_MANIFEST round-trip + negative bounds.
    {
        ModManifestMsg msg;
        msg.msg_flags = MF_IS_ACK | MF_HAS_DIFF | MF_COMPAT_OK;
        msg.sender_peer = 0;
        msg.mismatch_policy = (uint8_t)modsdk::MismatchPolicy::Warn;
        msg.diff_status = (uint8_t)modsdk::OverallMatchStatus::OptionalDiffs;
        msg.mod_proto_ver = 1;
        msg.required_count = 1;
        msg.optional_count = 1;
        msg.required_set_hash = 0xCAFE0123456789ABull;
        msg.status_text = "1 optional asset pack diff";

        ModManifestEntry e1;
        e1.id = "zilli.flora-editor";
        e1.version = "1.2.3";
        e1.kind = (uint8_t)modsdk::ModKind::SdkDll;
        e1.tier = (uint8_t)modsdk::ModTier::GameplaySync;
        e1.content_hash64 = 0x1122334455667788ull;
        e1.flags = EF_ENABLED | EF_LOADED;
        e1.channels = {{1, "flora_sync"}, {2, "editor_ops"}};

        ModManifestEntry e2;
        e2.id = "maxis.bp2-bot-parts";
        e2.version = "1.0.6";
        e2.kind = (uint8_t)modsdk::ModKind::Package;
        e2.tier = (uint8_t)modsdk::ModTier::AssetCompat;
        e2.content_hash64 = 0xAABBCCDDEEFF0011ull;
        e2.flags = EF_ENABLED | EF_MISMATCH;

        msg.entries = {e1, e2};
        msg.total_entries = 2;
        net::Writer w;
        msg.write(w);
        CHECK(!msg.has_pagination_trailer());

        net::Reader r(w.data.data(), w.size());
        ModManifestMsg got;
        CHECK(got.read(r) && got == msg && r.left() == 0);
        CHECK(got.page_index == 0 && got.page_count == 1 && got.total_entries == 2 && got.manifest_seq == 0);

        // Every truncation fails cleanly.
        for (size_t cut = 0; cut < w.size(); cut++) {
            net::Reader rc(w.data.data(), cut);
            ModManifestMsg bad;
            CHECK(!bad.read(rc) && bad.entries.empty());
        }

        // Oversized entry count (> 256) rejected immediately.
        {
            net::Writer wb;
            wb.u8(MF_NONE);
            wb.u8(0);
            wb.u8(0);
            wb.u8(0);
            wb.u16(1);
            wb.u16(0);
            wb.u16(0);
            put_u64(wb, 0);
            wb.str8("");
            wb.u16((uint16_t)(kMaxManifestEntries + 1));
            net::Reader rb(wb.data.data(), wb.size());
            ModManifestMsg bad;
            CHECK(!bad.read(rb));
        }

        // Invalid kind / tier / policy / diff_status / unknown flags rejected.
        {
            ModManifestMsg bad_pol = msg;
            bad_pol.mismatch_policy = 9;
            net::Writer wb;
            bad_pol.write(wb);
            net::Reader rb(wb.data.data(), wb.size());
            ModManifestMsg out;
            CHECK(!out.read(rb));
        }
        {
            ModManifestMsg bad_kind = msg;
            bad_kind.entries[0].kind = 99;
            net::Writer wb;
            bad_kind.write(wb);
            net::Reader rb(wb.data.data(), wb.size());
            ModManifestMsg out;
            CHECK(!out.read(rb));
        }
        {
            ModManifestMsg empty_id = msg;
            empty_id.entries[0].id = "";
            net::Writer wb;
            empty_id.write(wb);
            net::Reader rb(wb.data.data(), wb.size());
            ModManifestMsg out;
            CHECK(!out.read(rb));
        }
    }

    // 2. MSG_MOD_NET round-trip + reliable/unreliable size limits + routing validation.
    {
        // Reliable max payload (65535 bytes).
        ModNetPacket rel;
        rel.mod_id_hash = modsdk::mod_id_hash("author.big-mod");
        rel.channel_id = 42;
        rel.opcode = 0x1234;
        rel.flags = NF_BROADCAST | NF_RELIABLE;
        rel.target_peer = 0xFF;
        rel.sender_peer = 0;
        rel.payload.resize(kMaxReliablePayload);
        for (size_t i = 0; i < rel.payload.size(); i++)
            rel.payload[i] = (uint8_t)(i * 13 + 7);
        CHECK(rel.valid_for_send());
        net::Writer wr;
        rel.write(wr);
        net::Reader rr(wr.data.data(), wr.size());
        ModNetPacket got_rel;
        CHECK(got_rel.read(rr) && got_rel == rel && rr.left() == 0);

        // Unreliable max payload (1140 bytes) fits inside kMaxSingle (1163 bytes).
        ModNetPacket unrel;
        unrel.mod_id_hash = modsdk::mod_id_hash("author.fast-mod");
        unrel.channel_id = 3;
        unrel.opcode = 9;
        unrel.flags = NF_TO_PEER;
        unrel.target_peer = 2;
        unrel.sender_peer = 1;
        unrel.payload.assign(kMaxUnreliablePayload, 0x5Au);
        CHECK(unrel.valid_for_send());
        net::Writer wu;
        unrel.write(wu);
        CHECK(wu.size() <= net::Connection::kMaxSingle);
        net::Reader ru(wu.data.data(), wu.size());
        ModNetPacket got_unrel;
        CHECK(got_unrel.read(ru) && got_unrel == unrel && ru.left() == 0);

        // Unreliable packet claiming 1141 bytes on wire MUST be rejected!
        {
            net::Writer wbad;
            wbad.u32(unrel.mod_id_hash);
            wbad.u16(3);
            wbad.u16(9);
            wbad.u8(NF_TO_HOST); // unreliable
            wbad.u8(0);
            wbad.u8(1);
            wbad.u16((uint16_t)(kMaxUnreliablePayload + 1));
            std::vector<uint8_t> junk(kMaxUnreliablePayload + 1, 0xEE);
            wbad.raw(junk.data(), junk.size());
            net::Reader rbad(wbad.data.data(), wbad.size());
            ModNetPacket out;
            CHECK(!out.read(rbad));
        }

        // Invalid routing flags: 0 route, conflicting routes, unknown upper bits, zero mod_id_hash.
        for (uint8_t bad_flags : {(uint8_t)0, (uint8_t)NF_RELIABLE, (uint8_t)(NF_TO_HOST | NF_BROADCAST),
                                  (uint8_t)(NF_TO_HOST | 0x80u)}) {
            net::Writer wb;
            wb.u32(0x12345678u);
            wb.u16(1);
            wb.u16(1);
            wb.u8(bad_flags);
            wb.u8(0);
            wb.u8(1);
            wb.u16(0);
            net::Reader rb(wb.data.data(), wb.size());
            ModNetPacket out;
            CHECK(!out.read(rb));
        }
        {
            ModNetPacket zero_id = unrel;
            zero_id.mod_id_hash = 0;
            CHECK(!zero_id.valid_for_send());
            net::Writer wb;
            zero_id.write(wb);
            net::Reader rb(wb.data.data(), wb.size());
            ModNetPacket out;
            CHECK(!out.read(rb));
        }
        // Truncation check on unreliable packet.
        for (size_t cut = 0; cut < wu.size(); cut++) {
            net::Reader rc(wu.data.data(), cut);
            ModNetPacket out;
            CHECK(!out.read(rc));
        }
    }

    // 3. MSG_MOD_SYNC round-trip across all 7 subkinds + negative bounds.
    {
        for (uint8_t sk = 0; sk <= SYNC_MAX; sk++) {
            ModSyncMsg m;
            m.subkind = sk;
            m.mod_id_hash = modsdk::mod_id_hash("author.sync-mod");
            m.target_net_id = 1000u + sk;
            m.key = "option.key_" + std::to_string(sk);
            m.value = {1, 2, 3, sk, 0xFF};
            m.seq = 77u + sk;
            CHECK(m.valid_for_send());

            net::Writer w;
            m.write(w);
            net::Reader r(w.data.data(), w.size());
            ModSyncMsg got;
            CHECK(got.read(r) && got == m && r.left() == 0);

            for (size_t cut = 0; cut < w.size(); cut++) {
                net::Reader rc(w.data.data(), cut);
                ModSyncMsg bad;
                CHECK(!bad.read(rc));
            }
        }
        // Invalid subkind (SYNC_MAX + 1 = 7), zero hash, empty key, oversized key, and subkind value caps.
        {
            net::Writer wb;
            wb.u8((uint8_t)(SYNC_MAX + 1));
            wb.u32(12345u);
            wb.u32(0);
            wb.u32(1);
            wb.str8("k");
            wb.u16(0);
            net::Reader rb(wb.data.data(), wb.size());
            ModSyncMsg out;
            CHECK(!out.read(rb));
        }
        for (auto [sk, max_b] : std::vector<std::pair<uint8_t, size_t>>{
                 {SYNC_PUPPET_EXT, kMaxPuppetExtBytes},
                 {SYNC_OBJECT_OP, kMaxObjectOpBytes},
                 {SYNC_CREATION_SIDECAR, kMaxCreationSidecarBytes},
             }) {
            net::Writer wb;
            wb.u8(sk);
            wb.u32(12345u);
            wb.u32(0);
            wb.u32(1);
            wb.str8("k");
            wb.u16((uint16_t)(max_b + 1));
            std::vector<uint8_t> junk(max_b + 1, 0xAB);
            wb.raw(junk.data(), junk.size());
            net::Reader rb(wb.data.data(), wb.size());
            ModSyncMsg out;
            CHECK(!out.read(rb));
        }
        {
            net::Writer wb;
            wb.u8(SYNC_OPTION);
            wb.u32(12345u);
            wb.u32(0);
            wb.u32(1);
            wb.str8("");
            wb.u16(0);
            net::Reader rb(wb.data.data(), wb.size());
            ModSyncMsg out;
            CHECK(!out.read(rb));
        }
        {
            net::Writer wb;
            wb.u8(SYNC_WORLD_STORE);
            wb.u32(12345u);
            wb.u32(0);
            wb.u32(1);
            wb.str8(std::string(kMaxSyncKeyLen + 1, 'a'));
            wb.u16(0);
            net::Reader rb(wb.data.data(), wb.size());
            ModSyncMsg out;
            CHECK(!out.read(rb));
        }
    }

    // 4. Deterministic fuzz loop (2,000 adversarial random buffers across all 4 decoders).
    {
        std::mt19937 rng(0x50C0900Du);
        for (int iter = 0; iter < 2000; iter++) {
            size_t len = rng() % 256;
            std::vector<uint8_t> buf(len);
            for (auto& b : buf)
                b = (uint8_t)(rng() & 0xFFu);

            net::Reader r1(buf.data(), buf.size());
            net::ModHandshakeDigest d;
            (void)d.read(r1);

            net::Reader r2(buf.data(), buf.size());
            ModManifestMsg mf;
            (void)mf.read(r2);

            net::Reader r3(buf.data(), buf.size());
            ModNetPacket np;
            (void)np.read(r3);

            net::Reader r4(buf.data(), buf.size());
            ModSyncMsg sm;
            (void)sm.read(r4);

            net::Reader r5(buf.data(), buf.size());
            ModBlobMsg bm;
            (void)bm.read(r5);

            net::Reader r6(buf.data(), buf.size());
            PuppetExtPayload pe;
            (void)pe.read(r6);

            net::Reader r7(buf.data(), buf.size());
            WorldObjectPayload wo;
            (void)wo.read(r7);

            net::Reader r8(buf.data(), buf.size());
            CreationSidecarPayload cs;
            (void)cs.read(r8);
        }
    }
}

static void test_mod_json_and_modinfo_xml()
{
    printf("mod.json and ModInfo.xml parsers\n");
    using namespace modsdk;

    // 1. Full valid mod.json with UTF-8 BOM, unicode escapes, options, dependencies, claims, load order.
    const std::string json =
        "\xEF\xBB\xBF{"
        "  \"id\": \"zilli.flora-editor\","
        "  \"name\": \"Flora Editor \\u2605 \\uD83C\\uDF31\","
        "  \"version\": \"1.4.2\","
        "  \"author\": \"Noah Peterson\","
        "  \"description\": \"Restores the Flora Editor with co-op sync.\","
        "  \"kind\": \"hybrid\","
        "  \"tier\": \"gameplay_sync\","
        "  \"entry\": \"flora_editor.dll\","
        "  \"packages\": [\"flora_parts.package\", \"flora_ui.package\"],"
        "  \"min_coop_version\": \"0.9.0\","
        "  \"dependencies\": [{\"id\": \"coop.core-lib\", \"min_version\": \"1.0.0\"}],"
        "  \"load_after\": [\"maxis.bp1-creepy-cute\"],"
        "  \"load_before\": [\"author.theme-pack\"],"
        "  \"claims\": [\"editor.flora\", \"world.flora-gen\"],"
        "  \"channels\": [\"flora_sync\"],"
        "  \"options\": ["
        "    {\"key\": \"enabled\", \"label\": \"Enable Flora Sync\", \"kind\": \"toggle\", \"default_val\": true, \"host_synced\": true},"
        "    {\"key\": \"density\", \"label\": \"Flora Density\", \"kind\": \"choice\", \"choices\": [\"Low\", \"Normal\", \"Lush\"], \"default_val\": \"Lush\", \"host_synced\": true},"
        "    {\"key\": \"max_plants\", \"label\": \"Max Plants\", \"kind\": \"int\", \"min_val\": 10, \"max_val\": 500, \"default_val\": 120, \"host_synced\": false}"
        "  ]"
        "}";
    ModManifest m;
    std::string err;
    CHECK(parse_mod_json(json, m, &err));
    CHECK(m.id == "zilli.flora-editor");
    CHECK(m.name.find("Flora Editor") == 0 && m.name.find("\xE2\x98\x85") != std::string::npos &&
          m.name.find("\xF0\x9F\x8C\xB1") != std::string::npos);
    CHECK(m.version == "1.4.2" && m.author == "Noah Peterson");
    CHECK(m.kind == ModKind::Hybrid && m.tier == ModTier::GameplaySync);
    CHECK(m.entry == "flora_editor.dll" && m.packages.size() == 2 && m.packages[0] == "flora_parts.package");
    CHECK(m.min_coop_version == "0.9.0");
    CHECK(m.dependencies.size() == 1 && m.dependencies[0].id == "coop.core-lib" &&
          m.dependencies[0].min_version == "1.0.0");
    CHECK(m.load_after.size() == 1 && m.load_after[0] == "maxis.bp1-creepy-cute");
    CHECK(m.load_before.size() == 1 && m.load_before[0] == "author.theme-pack");
    CHECK(m.claims.size() == 2 && m.claims[0] == "editor.flora");
    CHECK(m.channels.size() == 1 && m.channels[0] == "flora_sync");
    CHECK(m.options.size() == 3);
    CHECK(m.options[0].kind == ModOptionKind::Toggle && m.options[0].default_val == 1 && m.options[0].host_synced);
    CHECK(m.options[1].kind == ModOptionKind::Choice && m.options[1].default_val == 2 && m.options[1].choices.size() == 3);
    CHECK(m.options[2].kind == ModOptionKind::IntRange && m.options[2].min_val == 10 && m.options[2].max_val == 500 &&
          m.options[2].default_val == 120 && !m.options[2].host_synced);

    // 2. Negative mod.json cases.
    ModManifest bad;
    CHECK(!parse_mod_json("{not valid json", bad, &err) && !err.empty());
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\"} trailing", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"Bad_Caps\",\"name\":\"N\",\"version\":\"1.0.0\"}", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\",\"entry\":\"../evil.dll\"}", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\",\"packages\":[\"/abs.package\"]}", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\",\"options\":[{\"key\":\"x\",\"kind\":\"int\",\"min_val\":10,\"max_val\":5,\"default_val\":7}]}", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\",\"options\":[{\"key\":\"x\",\"kind\":\"int\",\"min_val\":0,\"max_val\":10,\"default_val\":99}]}", bad, &err));
    CHECK(!parse_mod_json("{\"id\":\"ok.mod\",\"name\":\"N\",\"version\":\"1.0.0\",\"options\":[{\"key\":\"x\",\"kind\":\"choice\",\"choices\":[]}]}", bad, &err));
    // Deep nesting guard.
    std::string deep(64, '[');
    deep += std::string(64, ']');
    CHECK(!parse_mod_json(deep, bad, &err));

    // 3. Spore ModAPI .sporemod ModInfo.xml parsing (Dark Injection / Hybrid style).
    const std::string xml =
        "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
        "<!-- Spore ModAPI manifest -->\n"
        "<mod displayName=\"Dark Injection &amp; Extras\" unique=\"DI_9r\" version=\"9.3.2\" "
        "installerSystemVersion=\"1.0.1.2\" dllsBuild=\"2.5.120\" description=\"Darkspore parts &amp; hooks\">\n"
        "  <prerequisite game=\"GalacticAdventures\">DI_Core.package?DI_ForceSave.dll</prerequisite>\n"
        "  <component displayName=\"Dark UI\" unique=\"di_ui\" game=\"GalacticAdventures\">DI_UI.package</component>\n"
        "  <component displayName=\"Flexible Camera\" unique=\"di_cam\">DI_Cam.package</component>\n"
        "  <compatFile compatTargetFileName=\"BP1_Data.package\" compatTargetGame=\"GalacticAdventures\">DI_BP1Compat.package</compatFile>\n"
        "</mod>\n";
    SporeModXmlInfo xi;
    CHECK(parse_modinfo_xml(xml, xi, &err));
    CHECK(xi.display_name == "Dark Injection & Extras");
    CHECK(xi.unique_id == "DI_9r");
    CHECK(xi.version == "9.3.2");
    CHECK(xi.dlls_build == "2.5.120");
    CHECK(xi.prerequisites.size() == 2 && xi.prerequisites[0] == "DI_Core.package" &&
          xi.prerequisites[1] == "DI_ForceSave.dll");
    CHECK(xi.components.size() == 2 && xi.components[0] == "Dark UI" && xi.components[1] == "Flexible Camera");
    CHECK(xi.compat_files.size() == 2 && xi.compat_files[0] == "BP1_Data.package");

    ModManifest converted = modinfo_to_manifest(xi);
    CHECK(converted.id == "di_9r" && is_valid_mod_id(converted.id));
    CHECK(converted.kind == ModKind::Hybrid && converted.tier == ModTier::GameplaySync);
    CHECK(converted.entry == "DI_ForceSave.dll" && converted.packages.size() == 1 &&
          converted.packages[0] == "DI_Core.package");

    // Malformed XML rejected.
    SporeModXmlInfo bad_xml;
    CHECK(!parse_modinfo_xml("<notmod unique=\"x\"/>", bad_xml, &err));
    CHECK(!parse_modinfo_xml("<mod unique=\"unterminated>", bad_xml, &err));
    CHECK(!parse_modinfo_xml("<!-- unterminated comment <mod unique=\"a\"/>", bad_xml, &err));
}

static void test_load_order_and_conflicts()
{
    printf("dependency & load-order resolver (toposort, tie-break, cycles, claims)\n");
    using namespace modsdk;

    auto mk = [](std::string id, std::string ver = "1.0.0") {
        ModManifest m;
        m.id = std::move(id);
        m.name = m.id;
        m.version = std::move(ver);
        return m;
    };

    // 1. Deterministic topological sort with dependencies + load_after + load_before + alphabetical tie-break.
    {
        auto m_core = mk("core.base", "2.1.0");
        auto m_alpha = mk("alpha.mod", "1.0.0");
        m_alpha.dependencies.push_back({"core.base", "2.0.0", false});
        auto m_beta = mk("beta.mod", "1.0.0");
        m_beta.dependencies.push_back({"core.base", "1.5.0", false});
        auto m_early = mk("zz.early", "1.0.0");
        m_early.load_before.push_back("core.base");
        auto m_late = mk("aa.late", "1.0.0");
        m_late.load_after.push_back("beta.mod");

        // Run in two opposite input permutations; order MUST be identical!
        auto r1 = resolve_load_order({m_late, m_beta, m_alpha, m_core, m_early}, "0.9.0");
        auto r2 = resolve_load_order({m_early, m_core, m_alpha, m_beta, m_late}, "0.9.0");
        CHECK(r1.ok() && r2.ok());
        CHECK(r1.order == r2.order);
        const std::vector<std::string> expected = {"zz.early", "core.base", "alpha.mod", "beta.mod", "aa.late"};
        CHECK(r1.order == expected);
    }

    // 2. Missing dependency + transitive blockage + version mismatch.
    {
        auto lib = mk("lib.old", "1.2.0");
        auto bad_ver = mk("app.need-v2", "1.0.0");
        bad_ver.dependencies.push_back({"lib.old", "2.0.0", false});
        auto miss = mk("app.missing-dep", "1.0.0");
        miss.dependencies.push_back({"nonexistent.lib", "", false});
        auto downstream = mk("app.downstream", "1.0.0");
        downstream.dependencies.push_back({"app.missing-dep", "", false});
        auto healthy = mk("app.healthy", "1.0.0");

        auto r = resolve_load_order({lib, bad_ver, miss, downstream, healthy});
        CHECK(!r.ok());
        CHECK((r.order == std::vector<std::string>{"app.healthy", "lib.old"}));
        CHECK(r.blocked.size() == 3);
        bool saw_missing = false, saw_ver = false;
        for (const auto& iss : r.issues) {
            if (iss.kind == LoadIssueKind::MissingDependency && iss.mod_id == "app.missing-dep")
                saw_missing = true;
            if (iss.kind == LoadIssueKind::VersionMismatch && iss.mod_id == "app.need-v2")
                saw_ver = true;
        }
        CHECK(saw_missing && saw_ver);
    }

    // 3. Dependency / load_after cycle detection.
    {
        auto a = mk("cyc.a");
        auto b = mk("cyc.b");
        auto c = mk("cyc.c");
        auto ok = mk("good.mod");
        a.dependencies.push_back({"cyc.c", "", false});
        b.dependencies.push_back({"cyc.a", "", false});
        c.load_after.push_back("cyc.b");

        auto r = resolve_load_order({a, b, c, ok});
        CHECK(!r.ok());
        CHECK((r.order == std::vector<std::string>{"good.mod"}));
        CHECK(r.blocked.size() == 3);
        int cyc_issues = 0;
        for (const auto& iss : r.issues)
            cyc_issues += (iss.kind == LoadIssueKind::DependencyCycle);
        CHECK(cyc_issues == 3);
    }

    // 4. Exclusive claims conflict blocks both claimants while allowing unrelated mods.
    {
        auto a = mk("combat.overhaul-a");
        a.claims = {"combat.damage", "ui.hud"};
        auto b = mk("combat.overhaul-b");
        b.claims = {"Combat.Damage"}; // case-insensitive match!
        auto c = mk("cosmetic.stars");
        c.claims = {"visual.skybox"};

        auto r = resolve_load_order({a, b, c});
        CHECK(!r.ok());
        CHECK((r.order == std::vector<std::string>{"cosmetic.stars"}));
        CHECK((r.blocked == std::vector<std::string>{"combat.overhaul-a", "combat.overhaul-b"}));
        int claim_issues = 0;
        for (const auto& iss : r.issues)
            if (iss.kind == LoadIssueKind::ClaimsConflict && iss.claim_key == "combat.damage")
                claim_issues++;
        CHECK(claim_issues == 2);
    }

    // 5. min_coop_version gate.
    {
        auto future = mk("future.mod");
        future.min_coop_version = "1.0.0";
        auto now = mk("current.mod");
        now.min_coop_version = "0.8.18";
        auto r = resolve_load_order({future, now}, "0.8.18");
        CHECK(!r.ok());
        CHECK((r.order == std::vector<std::string>{"current.mod"}));
        CHECK((r.blocked == std::vector<std::string>{"future.mod"}));
        CHECK(r.issues.size() == 1 && r.issues[0].kind == LoadIssueKind::CoopVersionTooOld);
    }
}

static void test_classifier_and_dbpf_hashing()
{
    printf("3-tier classifier (stock/BP1/BP2_Data/loaders/RTSSHooks) & DBPF TGI + UPE hashing\n");
    using namespace modsdk;

    // 1. File classifier checks (13 vanilla/EP1 stock + BP1 + BP2_Data + loaders + hazards).
    const char* stock13[] = {
        "Data\\PatchData.package",        "Data/Spore_Audio1.package",       "Data/Spore_Audio2.package",
        "Data/Spore_Content.package",     "Data/Spore_Game.package",         "Data/Spore_Graphics.package",
        "Data/Spore_Pack_03.package",     "DataEP1/Spore_EP1_Content_01.package",
        "DataEP1/Spore_EP1_Content_02.package", "DataEP1/Spore_EP1_Data.package",
        "DataEP1/Spore_EP1_Locale_01.package",  "DataEP1/Spore_EP1_Locale_02.package",
        "Data/SporeCoop.package",
    };
    for (const char* p : stock13) {
        auto c = classify_file(p);
        CHECK(c.cls == FileClassification::StockPackage && c.is_stock && !c.is_hazard);
    }
    CHECK(classify_file("AppData\\Roaming\\Spore\\Pollination.package").cls == FileClassification::StockPackage);
    CHECK(classify_file("GraphicsCache_01.package").cls == FileClassification::StockPackage);

    auto bp1 = classify_file("BP1Content\\BoosterPack_01.package");
    CHECK(bp1.cls == FileClassification::DlcCreepyCute && bp1.suggested_tier == ModTier::AssetCompat);

    auto bp2 = classify_file("DataEP1\\BP2_Data.package");
    CHECK(bp2.cls == FileClassification::DlcBotParts && bp2.suggested_tier == ModTier::AssetCompat &&
          bp2.suggested_kind == ModKind::Package);
    auto bp2_davo = classify_file("DavosBP2_Data.package");
    CHECK(bp2_davo.cls == FileClassification::DlcBotParts);

    auto custom = classify_file("DataEP1\\ExpandedVanillaParty_v10.1.package");
    CHECK(custom.cls == FileClassification::CustomPackage && !custom.is_stock &&
          custom.suggested_kind == ModKind::Package);

    auto ribo = classify_file("ribosome\\ribosome.dll");
    CHECK(ribo.cls == FileClassification::ExternalLoader && ribo.suggested_kind == ModKind::ExternalLoader);
    auto mapi = classify_file("SporeModAPI-march2017.dll");
    CHECK(mapi.cls == FileClassification::ExternalLoader);
    auto sml = classify_file("SporeModLoader.dll");
    CHECK(sml.cls == FileClassification::ExternalLoader);
    auto rtss = classify_file("C:\\Program Files\\RTSS\\RTSSHooks.dll");
    CHECK(rtss.cls == FileClassification::CrashHazard && rtss.is_hazard);
    auto sdk = classify_file("mods/coop_mods/my.mod/my_mod.dll", /*in_sdk_mods_dir=*/true, false);
    CHECK(sdk.cls == FileClassification::NativeSdkDll && sdk.suggested_kind == ModKind::SdkDll &&
          sdk.suggested_tier == ModTier::GameplaySync);
    auto mlib = classify_file("SporebinEP1\\mLibs\\SolarSpore.dll", false, /*in_mlibs_dir=*/true);
    CHECK(mlib.cls == FileClassification::ModApiDll && mlib.suggested_kind == ModKind::ModApiBridge);

    // 2. DBPF Smart TGI split: cosmetic vs asset vs gameplay + order independence + UPE post-init audit.
    const dbpf::Record tex_rec = {{0x1001, tgi::kTypeDds, 0x00000000}, {1, 2, 3, 4, 5}};
    const dbpf::Record ui_rec = {{0x1002, tgi::kTypeSpui, 0x02DC343F}, {9, 8, 7}};
    const dbpf::Record cam_prop = {{0x1003, tgi::kTypeProp, tgi::kGroupCamera}, {0xAA, 0xBB}};
    const dbpf::Record part_prop = {{0x2001, tgi::kTypeProp, tgi::kGroupCreatureParts}, {0x10, 0x20, 0x30}};
    const dbpf::Record rule_prop = {{0x3001, tgi::kTypeProp, 0x40600100}, {0xDE, 0xAD, 0xBE, 0xEF}};
    const dbpf::Record eff_trig = {{0x3002, tgi::kTypeEffDir, 0x40626200}, {0x42, 0x43}};

    // Pure cosmetic package -> ClientOnly, gameplay_hash == 0, asset_hash == 0.
    {
        auto pkg = dbpf::write({tex_rec, ui_rec, cam_prop});
        PackageHashSummary s;
        CHECK(hash_dbpf_package(pkg, s));
        CHECK(s.gameplay_hash == 0 && s.asset_hash == 0 && s.cosmetic_hash != 0);
        CHECK(s.cosmetic_records == 3 && s.gameplay_records == 0 && s.asset_records == 0);
        CHECK(s.inferred_tier == ModTier::ClientOnly);
    }

    // Parts pack (.prop in creature parts + .rw4/.dds textures) -> AssetCompat, gameplay_hash == 0.
    {
        auto pkg = dbpf::write({tex_rec, part_prop});
        PackageHashSummary s;
        CHECK(hash_dbpf_package(pkg, s));
        CHECK(s.gameplay_hash == 0 && s.asset_hash != 0 && s.cosmetic_hash != 0);
        CHECK(s.asset_records == 1 && s.cosmetic_records == 1 && s.inferred_tier == ModTier::AssetCompat);
    }

    // Gameplay package: changing cosmetic texture does NOT alter gameplay_hash; reordering records preserves all hashes!
    {
        auto pkg_a = dbpf::write({tex_rec, part_prop, rule_prop, eff_trig});
        auto pkg_rev = dbpf::write({eff_trig, rule_prop, part_prop, tex_rec});
        dbpf::Record tex_hd = tex_rec;
        tex_hd.data = {99, 98, 97, 96, 95, 94};
        auto pkg_hd = dbpf::write({tex_hd, part_prop, rule_prop, eff_trig});

        PackageHashSummary sa, srev, shd;
        CHECK(hash_dbpf_package(pkg_a, sa));
        CHECK(hash_dbpf_package(pkg_rev, srev));
        CHECK(hash_dbpf_package(pkg_hd, shd));
        CHECK(sa.inferred_tier == ModTier::GameplaySync && sa.gameplay_records == 2 && sa.asset_records == 1 &&
              sa.cosmetic_records == 1);
        CHECK(sa.gameplay_hash == srev.gameplay_hash && sa.asset_hash == srev.asset_hash &&
              sa.cosmetic_hash == srev.cosmetic_hash);
        CHECK(sa.gameplay_hash == shd.gameplay_hash && sa.asset_hash == shd.asset_hash);
        CHECK(sa.cosmetic_hash != shd.cosmetic_hash);

        // UPE post-init PropertyList audit: cosmetic camera audit leaves gameplay_hash unchanged;
        // gameplay UPE audit changes gameplay_hash deterministically (order-independent)!
        PropAuditEntry upe_cam{tgi::kGroupCamera, 0x1111, 0x2222, {1, 2}};
        PropAuditEntry upe_gp1{0x40600100, 0xAAAA, 0x10119203, {0x01, 0x00, 0x00, 0x00}};
        PropAuditEntry upe_gp2{0x40600100, 0xBBBB, 0x10119204, {0x05}};

        PackageHashSummary s_cam, s_upe1, s_upe2;
        CHECK(hash_dbpf_package(pkg_a, s_cam, {upe_cam}));
        CHECK(s_cam.gameplay_hash == sa.gameplay_hash && s_cam.cosmetic_hash != sa.cosmetic_hash);

        CHECK(hash_dbpf_package(pkg_a, s_upe1, {upe_gp1, upe_gp2}));
        CHECK(hash_dbpf_package(pkg_a, s_upe2, {upe_gp2, upe_gp1}));
        CHECK(s_upe1.gameplay_hash != sa.gameplay_hash);
        CHECK(s_upe1.gameplay_hash == s_upe2.gameplay_hash);
        CHECK(s_upe1.upe_audit_entries == 2);

        // Invalid DBPF bytes return false cleanly.
        PackageHashSummary bad;
        CHECK(!hash_dbpf_package({1, 2, 3, 4}, bad));
    }

    // 3. compute_required_set_hash & build_handshake_digest.
    {
        wire::mods::ModManifestEntry req1{"a.mod", "1.0.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync,
                                          0x1111ull, wire::mods::EF_ENABLED, {}};
        wire::mods::ModManifestEntry opt1{"b.parts", "1.0.0", (uint8_t)ModKind::Package, (uint8_t)ModTier::AssetCompat,
                                          0x2222ull, wire::mods::EF_ENABLED, {}};
        wire::mods::ModManifestEntry cli1{"c.ui", "1.0.0", (uint8_t)ModKind::Package, (uint8_t)ModTier::ClientOnly,
                                          0x3333ull, wire::mods::EF_ENABLED, {}};
        wire::mods::ModManifestEntry dis1{"d.off", "1.0.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync,
                                          0x4444ull, wire::mods::EF_NONE, {}};

        auto d_vanilla = build_handshake_digest({opt1, cli1, dis1}, MismatchPolicy::Warn);
        CHECK(d_vanilla.required_count == 0 && d_vanilla.optional_count == 2 && d_vanilla.required_set_hash == 0);

        auto d1 = build_handshake_digest({req1, opt1, cli1, dis1}, MismatchPolicy::Strict);
        auto d2 = build_handshake_digest({cli1, dis1, opt1, req1}, MismatchPolicy::Strict);
        CHECK(d1.required_count == 1 && d1.optional_count == 2 && d1.policy_flags == (uint16_t)MismatchPolicy::Strict);
        CHECK(d1.required_set_hash != 0 && d1.required_set_hash == d2.required_set_hash);

        // Adding a gameplay UPE audit entry changes required_set_hash.
        PropAuditEntry upe{0x40600100, 0x1, 0x2, {7}};
        auto d_upe = build_handshake_digest({req1, opt1}, MismatchPolicy::Strict, {upe});
        CHECK(d_upe.required_set_hash != d1.required_set_hash);
    }
}

static void test_mod_diff_and_clipboard()
{
    printf("compute_mod_diff across Warn / Strict / Allow + format_modlist_clipboard\n");
    using namespace modsdk;
    using Entry = wire::mods::ModManifestEntry;

    Entry gp_ok{"mod.gameplay", "1.2.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync, 0xAAAAull,
                wire::mods::EF_ENABLED, {}};
    Entry gp_old_ver = gp_ok;
    gp_old_ver.version = "1.1.0";
    Entry gp_bad_hash = gp_ok;
    gp_bad_hash.content_hash64 = 0xBBBBull;
    Entry asset{"mod.botparts", "1.0.6", (uint8_t)ModKind::Package, (uint8_t)ModTier::AssetCompat, 0x1234ull,
                wire::mods::EF_ENABLED, {}};
    Entry client{"mod.hd-tex", "2.0.0", (uint8_t)ModKind::Package, (uint8_t)ModTier::ClientOnly, 0x5678ull,
                 wire::mods::EF_ENABLED, {}};
    Entry disabled{"mod.disabled", "1.0.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync, 0x9999ull,
                   wire::mods::EF_NONE, {}};

    // 1. Exact match (disabled mods ignored).
    {
        auto r = compute_mod_diff({gp_ok, asset, disabled}, {gp_ok, asset}, MismatchPolicy::Strict);
        CHECK(r.overall_status == OverallMatchStatus::Matched && r.allow_join && r.matched_count == 2 &&
              r.mismatch_count == 0);
    }

    // 2. Client-only difference never blocks under any policy.
    for (auto pol : {MismatchPolicy::Warn, MismatchPolicy::Strict, MismatchPolicy::Allow}) {
        auto r = compute_mod_diff({gp_ok}, {gp_ok, client}, pol);
        CHECK(r.overall_status == OverallMatchStatus::ClientOnlyDiffs && r.allow_join &&
              r.client_only_diff_count == 1 && r.mismatch_count == 0);
        bool found_cli = false;
        for (const auto& e : r.entries)
            if (e.id == "mod.hd-tex" && e.status == PeerModStatus::ClientOnly && !e.blocking)
                found_cli = true;
        CHECK(found_cli);
    }

    // 3. Optional asset difference yields OptionalDiffs and stays joinable.
    {
        auto r = compute_mod_diff({gp_ok, asset}, {gp_ok}, MismatchPolicy::Strict);
        CHECK(r.overall_status == OverallMatchStatus::OptionalDiffs && r.allow_join && r.optional_diff_count == 1);
        CHECK(r.entries[0].id == "mod.botparts" && r.entries[0].status == PeerModStatus::Missing);
    }

    // 4. Required GameplaySync mismatch across all 3 policies (Missing, Extra, VersionMismatch, HashMismatch).
    {
        Entry extra{"mod.peer-extra", "1.0.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync, 0x7777ull,
                    wire::mods::EF_ENABLED, {}};
        Entry gp_hash_host{"mod.tuning", "1.0.0", (uint8_t)ModKind::Package, (uint8_t)ModTier::GameplaySync,
                           0x1111ull, wire::mods::EF_ENABLED, {}};
        Entry gp_hash_peer = gp_hash_host;
        gp_hash_peer.content_hash64 = 0x2222ull;
        Entry gp_miss{"mod.host-only", "1.0.0", (uint8_t)ModKind::SdkDll, (uint8_t)ModTier::GameplaySync, 0x3333ull,
                      wire::mods::EF_ENABLED, {}};

        auto r_strict = compute_mod_diff({gp_ok, gp_hash_host, gp_miss}, {gp_old_ver, gp_hash_peer, extra},
                                         MismatchPolicy::Strict);
        auto r_warn = compute_mod_diff({gp_ok, gp_hash_host, gp_miss}, {gp_old_ver, gp_hash_peer, extra},
                                       MismatchPolicy::Warn);
        auto r_allow = compute_mod_diff({gp_ok, gp_hash_host, gp_miss}, {gp_old_ver, gp_hash_peer, extra},
                                        MismatchPolicy::Allow);

        CHECK(r_strict.overall_status == OverallMatchStatus::Mismatch && !r_strict.allow_join &&
              r_strict.mismatch_count == 4);
        CHECK(r_warn.overall_status == OverallMatchStatus::Mismatch && r_warn.allow_join &&
              r_warn.mismatch_count == 4);
        CHECK(r_allow.overall_status == OverallMatchStatus::Mismatch && r_allow.allow_join &&
              r_allow.mismatch_count == 4);

        auto find_status = [&](const ModMatchReport& rep, const std::string& id) {
            for (const auto& e : rep.entries)
                if (e.id == id)
                    return e.status;
            return PeerModStatus::Matched;
        };
        CHECK(find_status(r_strict, "mod.gameplay") == PeerModStatus::VersionMismatch);
        CHECK(find_status(r_strict, "mod.tuning") == PeerModStatus::HashMismatch);
        CHECK(find_status(r_strict, "mod.host-only") == PeerModStatus::Missing);
        CHECK(find_status(r_strict, "mod.peer-extra") == PeerModStatus::Extra);

        // Clipboard formatting contains mod info, status, and zero U+2014 em dashes.
        std::string clip = format_modlist_clipboard({gp_ok, asset, client}, "0.9.0", &r_strict);
        CHECK(clip.find("SporeCoop Modlist (0.9.0)") != std::string::npos);
        CHECK(clip.find("mod.gameplay v1.2.0") != std::string::npos);
        CHECK(clip.find("VersionMismatch") != std::string::npos);
        CHECK(clip.find("\xE2\x80\x94") == std::string::npos);
    }
}

static void test_rate_limiter_and_store_feature()
{
    printf("ModNetLimiter, canonical FNV-1a mod_id_hash, and store_feature_name\n");
    using namespace modsdk;

    // 1. Canonical FNV-1a 32-bit test vectors.
    CHECK(mod_id_hash("") == 0x811C9DC5u);
    CHECK(mod_id_hash("a") == 0xE40C292Cu);
    CHECK(mod_id_hash("foobar") == 0xBF9CF968u);
    CHECK(mod_id_hash("zilli.flora-editor") == mod_id_hash_sv("zilli.flora-editor"));
    CHECK(mod_id_hash("mod.a") != mod_id_hash("mod.b"));

    // 2. store_feature_name sanitization and pstore regex ^[a-z0-9._-]{1,40}$.
    CHECK(store_feature_name("zilli.flora-editor") == "mod.zilli.flora-editor");
    CHECK(store_feature_name("Author/My Mod v2!") == "mod.author_my_mod_v2_");
    CHECK(store_feature_name("..bad..dots..") == "mod.bad.dots");
    CHECK(store_feature_name("!!!///...") == "");
    std::string long_feat = store_feature_name("author.very-long-mod-identifier-exceeding-forty-characters-total");
    CHECK(long_feat.size() == 40 && long_feat.rfind("mod.", 0) == 0 && is_valid_store_feature(long_feat));
    for (const char* sample : {"a.b", "UPPER_CASE", "mod-123", "x..y", "space name"}) {
        std::string f = store_feature_name(sample);
        CHECK(!f.empty() && f.rfind("mod.", 0) == 0 && is_valid_store_feature(f));
    }

    // 3. ModNetLimiter: byte burst (128 KiB), sustained rate (64 KiB/s), packet cap (120 pkt/s), isolation.
    {
        ModNetLimiter lim;
        const uint32_t m1 = mod_id_hash("mod.one");
        const uint32_t m2 = mod_id_hash("mod.two");

        // Consume full 128 KiB burst across two 64 KiB packets at t=10.0.
        CHECK(lim.allow(1, m1, 65536, 10.0));
        CHECK(lim.allow(1, m1, 65536, 10.0));
        // Next byte at same timestamp is rejected!
        CHECK(!lim.allow(1, m1, 1, 10.0));
        // Independent mod m2 and peer 2 are unaffected!
        CHECK(lim.allow(1, m2, 65536, 10.0));
        CHECK(lim.allow(2, m1, 65536, 10.0));

        // After 1.0 second, 64 KiB refills for (1, m1).
        CHECK(lim.allow(1, m1, 65536, 11.0));
        CHECK(!lim.allow(1, m1, 1, 11.0));

        // Packet-rate cap: 120 tiny packets in burst at t=20.0 succeed, 121st fails!
        int ok_pkts = 0;
        for (int i = 0; i < 125; i++)
            ok_pkts += lim.allow(3, m1, 16, 20.0) ? 1 : 0;
        CHECK(ok_pkts == 120);
        // After 0.5 s, 60 packet tokens refill.
        int refill_pkts = 0;
        for (int i = 0; i < 70; i++)
            refill_pkts += lim.allow(3, m1, 16, 20.5) ? 1 : 0;
        CHECK(refill_pkts == 60);

        // Single packet larger than burst_bytes (128 KiB) is always rejected.
        CHECK(!lim.allow(2, m2, 128 * 1024 + 1, 30.0));

        // Backwards timestamp and NaN never crash or grant negative tokens.
        CHECK(lim.allow(2, m2, 1024, 25.0));
        CHECK(lim.allow(2, m2, 1024, std::numeric_limits<double>::quiet_NaN()));

        // Per-bucket and aggregate stats + forget_peer cleanup.
        ModNetLimiter::Stats bs{};
        CHECK(lim.bucket_stats(1, m1, bs) && bs.accepted_packets == 3 && bs.dropped_packets == 2);
        lim.forget_peer(1);
        CHECK(!lim.bucket_stats(1, m1, bs) && !lim.bucket_stats(1, m2, bs));
        CHECK(lim.bucket_stats(2, m1, bs));

        // P0-1: Per-peer aggregate byte & packet budget blocks mod_id_hash spray!
        lim.clear();
        int spray_byte_ok = 0;
        for (uint32_t h = 1; h <= 20; h++)
            spray_byte_ok += lim.allow(7, h, 65536, 50.0) ? 1 : 0;
        CHECK(spray_byte_ok == 8); // 8 * 64 KiB = 512 KiB per-peer burst ceiling

        int spray_pkt_ok = 0;
        for (uint32_t h = 100; h < 450; h++)
            spray_pkt_ok += lim.allow(8, h, 16, 60.0) ? 1 : 0;
        CHECK(spray_pkt_ok == 300); // 300 pkt/s per-peer aggregate packet burst ceiling

        // P0-1: Per-peer bucket quota (kMaxBucketsPerPeer) prevents one peer from evicting honest peers!
        lim.clear();
        CHECK(lim.allow(2, 0xCAFEu, 32, 1.0)); // Honest peer 2 bucket
        for (uint32_t h = 1; h <= ModNetLimiter::kMaxBucketsPerPeer + 64; h++)
            CHECK(lim.allow(1, h, 32, (double)h));
        CHECK(lim.peer_bucket_count(1) == ModNetLimiter::kMaxBucketsPerPeer);
        CHECK(lim.peer_bucket_count(2) == 1u);
        CHECK(lim.bucket_stats(2, 0xCAFEu, bs) && bs.accepted_packets == 1);

        // Multi-peer total bucket cap still stays bounded at kMaxBuckets.
        lim.clear();
        for (uint8_t peer = 1; peer <= 5; peer++) {
            for (uint32_t h = 1; h <= 250; h++)
                CHECK(lim.allow(peer, h, 32, (double)h));
        }
        CHECK(lim.stats().active_buckets == ModNetLimiter::kMaxBuckets);

        // P0-1: ModManifestLimiter (2/5s, burst 4) + forget_peer.
        ModManifestLimiter mlim;
        CHECK(mlim.allow(1, 10.0));
        CHECK(mlim.allow(1, 10.0));
        CHECK(mlim.allow(1, 10.0));
        CHECK(mlim.allow(1, 10.0));
        CHECK(!mlim.allow(1, 10.0)); // 5th blocked
        CHECK(mlim.allow(2, 10.0));  // peer 2 unaffected
        CHECK(mlim.allow(1, 12.6));  // 1 token refilled after > 2.5 s
        CHECK(!mlim.allow(1, 12.6));
        mlim.forget_peer(1);
        CHECK(mlim.allow(1, 12.6));
    }
}

static void test_p0_p1_hardening_and_bem_strip()
{
    using namespace modsdk;

    // P1-6: TgiHashAccumulator bit-for-bit parity with hash_tgi_records + order-independent UPE hashing.
    {
        std::vector<dbpf::Record> recs = {
            {{0x11111111u, tgi::kTypeProp, 0x02AE0C7Eu}, {1, 2, 3, 4}},            // GameplayCritical (.prop)
            {{0x22222222u, tgi::kTypeProp, tgi::kGroupCreatureParts}, {5, 6}},     // AssetPart (creature part .prop)
            {{0x33333333u, tgi::kTypeRw4, 0x00000000u}, {9, 8, 7}},                // CosmeticClientOnly (.rw4)
        };
        const PackageHashSummary ref = hash_tgi_records(recs);

        TgiHashAccumulator acc;
        // Feed in canonical sorted (type, group, instance) order matching hash_tgi_records.
        std::vector<dbpf::Record> sorted_recs = recs;
        std::sort(sorted_recs.begin(), sorted_recs.end(), [](const dbpf::Record& a, const dbpf::Record& b) {
            if (a.key.type != b.key.type) return a.key.type < b.key.type;
            if (a.key.group != b.key.group) return a.key.group < b.key.group;
            return a.key.instance < b.key.instance;
        });
        for (const auto& r : sorted_recs)
            acc.add_record(r.key.type, r.key.group, r.key.instance, r.data.data(), r.data.size());
        const PackageHashSummary streamed = acc.finish();
        CHECK(streamed.gameplay_hash == ref.gameplay_hash);
        CHECK(streamed.asset_hash == ref.asset_hash);
        CHECK(streamed.cosmetic_hash == ref.cosmetic_hash);
        CHECK(streamed.gameplay_records == ref.gameplay_records);
        CHECK(streamed.asset_records == ref.asset_records);
        CHECK(streamed.cosmetic_records == ref.cosmetic_records);

        std::vector<std::pair<uint64_t, uint64_t>> pkgs_a = {{0x2222u, 0x2000u}, {0x1111u, 0x1000u}};
        std::vector<std::pair<uint64_t, uint64_t>> pkgs_b = {{0x1111u, 0x1000u}, {0x2222u, 0x2000u}};
        std::vector<PropAuditEntry> upe_a = {
            {0x02AE0C7Eu, 2u, 0xAAu, {1, 2, 3, 4}},
            {0x02AE0C7Eu, 1u, 0xBBu, {5, 6, 7, 8}},
            {tgi::kGroupSkinPaints, 3u, 0xCCu, {9, 9}}, // cosmetic UPE: must NOT alter gameplay or asset hash!
        };
        std::vector<PropAuditEntry> upe_b = {
            {0x02AE0C7Eu, 1u, 0xBBu, {5, 6, 7, 8}},
            {0x02AE0C7Eu, 2u, 0xAAu, {1, 2, 3, 4}},
        };
        std::vector<PropAuditEntry> upe_c = upe_b;
        upe_c.push_back({tgi::kGroupCreatureParts, 4u, 0xDDu, {7, 7}}); // asset UPE: alters asset hash only
        uint64_t gp1 = 0, as1 = 0, gp2 = 0, as2 = 0, gp3 = 0, as3 = 0;
        combine_package_and_upe_hashes(pkgs_a, upe_a, gp1, as1);
        combine_package_and_upe_hashes(pkgs_b, upe_b, gp2, as2);
        combine_package_and_upe_hashes(pkgs_b, upe_c, gp3, as3);
        CHECK(gp1 != 0u && gp1 == gp2 && as1 == as2);
        CHECK(gp3 == gp1 && as3 != as1);
    }

    // P1-7 & P2-5: Option key, INI token, reserved sporecoop.* mod IDs, safe path, and option tooltip parsing.
    {
        CHECK(is_valid_option_key("bonus_dna"));
        CHECK(is_valid_option_key("hud.line-1"));
        CHECK(!is_valid_option_key(""));
        CHECK(!is_valid_option_key("kv:secret"));
        CHECK(!is_valid_option_key("KV:secret"));
        CHECK(!is_valid_option_key("BadKey"));
        CHECK(!is_valid_option_key("bad key"));

        CHECK(is_valid_ini_token("my_section.1-a"));
        CHECK(!is_valid_ini_token(""));
        CHECK(!is_valid_ini_token("sec]\n[evil"));
        CHECK(!is_valid_ini_token("a=b"));
        CHECK(!is_valid_ini_token("has space"));

        CHECK(is_valid_mod_id("example.hello_coop"));
        CHECK(is_valid_mod_id("sporecoop.compathub"));
        CHECK(is_valid_mod_id("console"));
        CHECK(is_valid_mod_id("com0"));
        CHECK(is_valid_mod_id("com10"));
        CHECK(!is_valid_mod_id("sporecoop"));
        CHECK(!is_valid_mod_id("sporecoop.diag"));
        CHECK(!is_valid_mod_id("sporecoop.limits"));
        CHECK(!is_valid_mod_id("sporecoop.custom"));
        // P2-10: Windows reserved device names & trailing dots/spaces rejected in portable is_valid_mod_id.
        CHECK(!is_valid_mod_id("con"));
        CHECK(!is_valid_mod_id("prn"));
        CHECK(!is_valid_mod_id("aux"));
        CHECK(!is_valid_mod_id("nul"));
        CHECK(!is_valid_mod_id("com1"));
        CHECK(!is_valid_mod_id("com9"));
        CHECK(!is_valid_mod_id("lpt1"));
        CHECK(!is_valid_mod_id("lpt9"));
        CHECK(!is_valid_mod_id("con.mod"));
        CHECK(!is_valid_mod_id("nul.pack"));
        CHECK(!is_valid_mod_id("com1.dat"));
        CHECK(!is_valid_mod_id("lpt4.mod"));
        CHECK(!is_valid_mod_id("my.mod."));
        CHECK(!is_valid_mod_id("my.mod "));
        // modinfo_to_manifest sanitizes reserved/trailing-dot XML IDs into a valid mod_id.
        {
            SporeModXmlInfo rx;
            rx.unique_id = "CON";
            rx.display_name = "Reserved";
            CHECK(is_valid_mod_id(modinfo_to_manifest(rx).id));
            rx.unique_id = "my.mod.";
            CHECK(is_valid_mod_id(modinfo_to_manifest(rx).id));
        }

        ModManifest m{};
        std::string err;
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"sdk_dll","tier":"client_only","entry":"bad.exe"})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"sdk_dll","tier":"client_only","entry":"dir/"})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"sdk_dll","tier":"client_only","entry":"dir\\"})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"sdk_dll","tier":"client_only","entry":"a/../b.dll"})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["bad.txt"]})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["dir/"]})", m, &err));
        CHECK(!parse_mod_json(R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["ok.package"],"options":[{"key":"kv:bad","label":"X","kind":"toggle"}]})", m, &err));

        CHECK(parse_mod_json(
            R"({"id":"a.b","name":"A","version":"1.0.0","kind":"sdk_dll","tier":"client_only","entry":"sub/mod.dll"})",
            m, &err));
        CHECK(parse_mod_json(
            R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["ok.package"],"options":[{"key":"opt_one","label":"Opt","kind":"toggle","tooltip":"Helpful tip"}]})",
            m, &err));
        CHECK(m.options.size() == 1u && m.options[0].tooltip == "Helpful tip");

        // P1-1: 4-component hotfix SemVer support (e.g. SporeCoop 0.8.18.1 hotfix tags).
        const SemVer v0818 = parse_semver("0.8.18");
        const SemVer v08180 = parse_semver("0.8.18.0");
        const SemVer v08181 = parse_semver("0.8.18.1");
        const SemVer v08182 = parse_semver("0.8.18.2");
        const SemVer v08181rc = parse_semver("v0.8.18.1-rc1+build42");
        CHECK(v0818.valid && v0818.major == 0 && v0818.minor == 8 && v0818.patch == 18 && v0818.hotfix == 0);
        CHECK(v08180.valid && v08180 == v0818);
        CHECK(v08181.valid && v08181.hotfix == 1);
        CHECK(v08182.valid && v08182.hotfix == 2);
        CHECK(v08181rc.valid && v08181rc.hotfix == 1 && v08181rc.prerelease == "rc1");
        CHECK(!parse_semver("0.8.18.1.2").valid);
        CHECK(!parse_semver("0.8.18.").valid);
        CHECK(compare_semver(v0818, v08180) == 0);
        CHECK(compare_semver(v08181, v0818) > 0);
        CHECK(compare_semver(v0818, v08181) < 0);
        CHECK(compare_semver(v08182, v08181) > 0);
        CHECK(compare_semver(v08181, v08181rc) > 0);
        CHECK(version_satisfies("0.8.18.1", "0.8.18"));
        CHECK(version_satisfies("0.8.18.1", "0.8.18.1"));
        CHECK(version_satisfies("0.8.18.2", "0.8.18.1"));
        CHECK(!version_satisfies("0.8.18", "0.8.18.1"));
        CHECK(!version_satisfies("0.8.18.1", "0.8.18.2"));

        // mod.json & resolve_load_order honor 4-component min_coop_version and hotfix coop_version.
        ModManifest hotfix_ok{};
        ModManifest hotfix_too_new{};
        CHECK(parse_mod_json(
            R"({"id":"test.hotfix_ok","name":"HF OK","version":"1.0.0.1","kind":"package","tier":"asset_compat","packages":["a.package"],"min_coop_version":"0.8.18.1"})",
            hotfix_ok, &err));
        CHECK(parse_mod_json(
            R"({"id":"test.hotfix_new","name":"HF New","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["b.package"],"min_coop_version":"0.8.18.2"})",
            hotfix_too_new, &err));
        const LoadOrderResult hf_res = resolve_load_order({hotfix_ok, hotfix_too_new}, "0.8.18.1");
        CHECK(hf_res.order.size() == 1u && hf_res.order[0] == "test.hotfix_ok");
        CHECK(hf_res.blocked.size() == 1u && hf_res.blocked[0] == "test.hotfix_new");

        // P2-1 schema parity: bool default only accepted for toggle, rejected for int_range / choice.
        CHECK(parse_mod_json(
            R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["ok.package"],"options":[{"key":"flag","label":"F","kind":"toggle","default":true}]})",
            m, &err));
        CHECK(m.options.size() == 1u && m.options[0].default_val == 1);
        CHECK(!parse_mod_json(
            R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["ok.package"],"options":[{"key":"num","label":"N","kind":"int_range","min_val":0,"max_val":10,"default":true}]})",
            m, &err));
        CHECK(!parse_mod_json(
            R"({"id":"a.b","name":"A","version":"1.0.0","kind":"package","tier":"asset_compat","packages":["ok.package"],"options":[{"key":"ch","label":"C","kind":"choice","choices":["A","B"],"default":false}]})",
            m, &err));
    }

    // P0-9: model_paint::strip_bem_blocks leaf stripping, ancestor/root protection, and index remapping.
    {
        auto make_bem = []() {
            model_paint::BemModel bem;
            bem.version = 5;
            bem.block_count = 4;
            bem.unk = 0;
            bem.blocks.assign(4u * model_paint::kBemBlockBytes, 0u);
            auto set_blk = [&](uint32_t idx, uint32_t grp, uint32_t id, uint32_t parent, uint32_t sym) {
                uint8_t* p = bem.blocks.data() + (size_t)idx * model_paint::kBemBlockBytes;
                model_paint::put_u32_le(p + 0, grp);
                model_paint::put_u32_le(p + 4, id);
                model_paint::put_u32_le(p + 8, parent);
                model_paint::put_u32_le(p + 12, sym);
            };
            set_blk(0, 0x40626000u, 0x100u, 0xFFFFFFFFu, 0xFFFFFFFFu); // root
            set_blk(1, 0x40626000u, 0x200u, 0u, 2u);                   // left limb (parent 0, sym 2)
            set_blk(2, 0x40626000u, 0x300u, 0u, 1u);                   // right limb (leaf, sym 1)
            set_blk(3, 0x40626000u, 0x400u, 1u, 0xFFFFFFFFu);          // claw attached to block 1
            return bem;
        };

        // Case 1: omit leaf block 2 -> stripped cleanly; block 1 sym cleared, block 3 parent stays 1.
        auto bem1 = make_bem();
        std::vector<uint8_t> mask1 = {0, 0, 1, 0};
        CHECK(model_paint::strip_bem_blocks(bem1, mask1) == 1u);
        CHECK(bem1.block_count == 3u);
        CHECK(mask1[2] == 1u);
        CHECK(model_paint::read_u32_le(bem1.blocks.data() + 1 * model_paint::kBemBlockBytes + 12) == 0xFFFFFFFFu);
        CHECK(model_paint::read_u32_le(bem1.blocks.data() + 2 * model_paint::kBemBlockBytes + 4) == 0x400u);
        CHECK(model_paint::read_u32_le(bem1.blocks.data() + 2 * model_paint::kBemBlockBytes + 8) == 1u);

        // Case 2: omit root (0) and ancestor (1) of kept child (3) -> both protected (mask cleared).
        auto bem2 = make_bem();
        std::vector<uint8_t> mask2 = {1, 1, 0, 0};
        CHECK(model_paint::strip_bem_blocks(bem2, mask2) == 0u);
        CHECK(bem2.block_count == 4u && mask2[0] == 0u && mask2[1] == 0u);

        // Case 3: omit both parent (1) and child (3) -> both stripped; block 2 shifts to index 1.
        auto bem3 = make_bem();
        std::vector<uint8_t> mask3 = {0, 1, 0, 1};
        CHECK(model_paint::strip_bem_blocks(bem3, mask3) == 2u);
        CHECK(bem3.block_count == 2u && mask3[1] == 1u && mask3[3] == 1u);
        CHECK(model_paint::read_u32_le(bem3.blocks.data() + 1 * model_paint::kBemBlockBytes + 4) == 0x300u);
        CHECK(model_paint::read_u32_le(bem3.blocks.data() + 1 * model_paint::kBemBlockBytes + 8) == 0u);
        CHECK(model_paint::read_u32_le(bem3.blocks.data() + 1 * model_paint::kBemBlockBytes + 12) == 0xFFFFFFFFu);

        // Encode -> decode round-trip succeeds cleanly.
        std::vector<uint8_t> raw;
        model_paint::BemModel decoded;
        CHECK(model_paint::encode_bem(bem3, raw));
        CHECK(model_paint::decode_bem(raw, decoded));
        CHECK(decoded.block_count == 2u);
    }
}

static void test_mod_blob_wire_and_assembler()
{
    printf("MSG_MOD_BLOB (86), content_hash64, BlobTransferAssembler, and BlobTransferLimiter\n");
    using namespace modsdk;
    using namespace wire::mods;

    // 1. content_hash64 determinism, non-zero invariant, avalanche, and length sensitivity.
    {
        uint64_t h_empty = content_hash64(nullptr, 0);
        uint8_t dummy = 0;
        CHECK(h_empty != 0 && h_empty == content_hash64(&dummy, 0));
        uint8_t z1[1] = {0}, z2[2] = {0, 0};
        uint64_t hz1 = content_hash64(z1, 1);
        uint64_t hz2 = content_hash64(z2, 2);
        CHECK(hz1 != 0 && hz2 != 0 && hz1 != h_empty && hz1 != hz2);

        std::vector<uint8_t> a(1024);
        for (size_t i = 0; i < a.size(); i++)
            a[i] = (uint8_t)(i * 37u + 11u);
        std::vector<uint8_t> b = a;
        b[512] ^= 0x01u;
        CHECK(content_hash64(a) == content_hash64(a.data(), a.size()));
        CHECK(content_hash64(a) != content_hash64(b));
    }

    // 2. ModBlobMsg round-trip across all 4 subkinds + strict truncation & negative checks.
    {
        const uint32_t mhash = mod_id_hash("author.assets");
        for (uint8_t sk : {BLOB_ANNOUNCE, BLOB_REQUEST, BLOB_NOT_FOUND}) {
            ModBlobMsg m;
            m.subkind = sk;
            m.flags = (sk == BLOB_ANNOUNCE) ? (BF_COMPRESSED | BF_BROADCAST) : BF_NONE;
            m.sender_peer = 0;
            m.target_peer = 2;
            m.mod_id_hash = mhash;
            m.blob_hash64 = 0x1122334455667788ull;
            m.total_size = (sk == BLOB_ANNOUNCE) ? 100000u : 0u;
            m.chunk_index = 0;
            m.chunk_count = (sk == BLOB_ANNOUNCE) ? 4u : 0u;
            CHECK(m.valid_for_send());

            net::Writer w;
            m.write(w);
            net::Reader r(w.data.data(), w.size());
            ModBlobMsg got;
            CHECK(got.read(r) && got == m && r.left() == 0);
            for (size_t cut = 0; cut < w.size(); cut++) {
                net::Reader rc(w.data.data(), cut);
                ModBlobMsg bad;
                CHECK(!bad.read(rc));
            }
        }

        // Max 32 KiB BLOB_CHUNK round-trip.
        {
            ModBlobMsg ch;
            ch.subkind = BLOB_CHUNK;
            ch.flags = BF_COMPRESSED;
            ch.sender_peer = 1;
            ch.target_peer = 0;
            ch.mod_id_hash = mhash;
            ch.blob_hash64 = 0xFEEDFACECAFEBEEFull;
            ch.total_size = kMaxBlobBytes;
            ch.chunk_index = 255;
            ch.chunk_count = kMaxBlobChunks;
            ch.payload.resize(kMaxBlobChunkBytes);
            for (size_t i = 0; i < ch.payload.size(); i++)
                ch.payload[i] = (uint8_t)(i ^ 0x5Au);
            CHECK(ch.valid_for_send());

            net::Writer w;
            ch.write(w);
            net::Reader r(w.data.data(), w.size());
            ModBlobMsg got;
            CHECK(got.read(r) && got == ch && r.left() == 0);
        }

        // Helper to write raw ModBlobMsg header + payload bytes for negative testing.
        auto make_raw = [](uint8_t sk, uint8_t fl, uint32_t mh, uint64_t bh, uint32_t tot, uint16_t ci, uint16_t cc,
                           const std::vector<uint8_t>& pay) {
            net::Writer w;
            w.u8(sk);
            w.u8(fl);
            w.u8(1);
            w.u8(0);
            w.u32(mh);
            put_u64(w, bh);
            w.u32(tot);
            w.u16(ci);
            w.u16(cc);
            w.u16((uint16_t)pay.size());
            if (!pay.empty())
                w.raw(pay.data(), pay.size());
            return w.data;
        };
        auto check_bad = [](const std::vector<uint8_t>& raw) {
            net::Reader r(raw.data(), raw.size());
            ModBlobMsg out;
            CHECK(!out.read(r) && out.payload.empty());
        };

        check_bad(make_raw(4, 0, mhash, 1, 10, 0, 1, {}));                                      // invalid subkind
        check_bad(make_raw(BLOB_ANNOUNCE, 0x80, mhash, 1, 10, 0, 1, {}));                       // unknown flags
        check_bad(make_raw(BLOB_ANNOUNCE, 0, 0, 1, 10, 0, 1, {}));                              // zero mod_id_hash
        check_bad(make_raw(BLOB_ANNOUNCE, 0, mhash, 0, 10, 0, 1, {}));                          // zero blob_hash64
        check_bad(make_raw(BLOB_ANNOUNCE, 0, mhash, 1, kMaxBlobBytes + 1, 0, 256, {}));         // > 8 MiB
        check_bad(make_raw(BLOB_ANNOUNCE, 0, mhash, 1, 100, 0, kMaxBlobChunks + 1, {}));        // > 256 chunks
        check_bad(make_raw(BLOB_ANNOUNCE, 0, mhash, 1, 100, 2, 2, {}));                         // chunk_index >= count
        check_bad(make_raw(BLOB_ANNOUNCE, 0, mhash, 1, 100, 0, 1, {1, 2, 3}));                  // payload on ANNOUNCE
        check_bad(make_raw(BLOB_REQUEST, 0, mhash, 1, 0, 0, 0, {1}));                           // payload on REQUEST
        check_bad(make_raw(BLOB_NOT_FOUND, 0, mhash, 1, 0, 0, 0, {1}));                         // payload on NOT_FOUND
        check_bad(make_raw(BLOB_CHUNK, 0, mhash, 1, 100, 0, 1, {}));                            // empty payload on CHUNK
        check_bad(make_raw(BLOB_CHUNK, 0, mhash, 1, 100, 0, 1, std::vector<uint8_t>(50, 1)));   // 1 chunk != total_size
        check_bad(make_raw(BLOB_CHUNK, 0, mhash, 1, 100000, 0, 2, std::vector<uint8_t>(10, 1))); // total > count*32KiB
        check_bad(make_raw(BLOB_CHUNK, 0, mhash, 1, kMaxBlobChunkBytes + 1, 0, 2,
                           std::vector<uint8_t>(kMaxBlobChunkBytes + 1, 1))); // payload > 32768 B
    }

    // 3. BlobTransferAssembler: out-of-order reassembly, duplicate tolerance, hash mismatch, cap, prune, forget_peer.
    {
        const uint32_t mhash = mod_id_hash("author.texpack");
        std::vector<uint8_t> blob(100000); // 4 chunks: 32768 + 32768 + 32768 + 1696
        for (size_t i = 0; i < blob.size(); i++)
            blob[i] = (uint8_t)((i * 17u + (i >> 8)) & 0xFFu);

        uint64_t bh = 0;
        auto chunks = BlobTransferAssembler::split_blob(1, 0, mhash, blob.data(), blob.size(), BF_NONE,
                                                        BlobTransferAssembler::kChunkSize, &bh);
        CHECK(chunks.size() == 4 && bh == content_hash64(blob));

        BlobTransferAssembler asm_;
        BlobTransferAssembler::CompletedBlob done;
        // Out-of-order delivery: 2, 0, duplicate 2, 3, 1.
        CHECK(asm_.push_chunk(1, chunks[2], 10.0, &done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.active_count() == 1 && asm_.has_active(1, mhash, bh));
        CHECK(asm_.push_chunk(1, chunks[0], 11.0, &done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.push_chunk(1, chunks[2], 12.0, &done) == BlobTransferAssembler::Status::Duplicate);
        // Mismatched total_size or chunk_count mid-transfer rejected without corrupting transfer!
        ModBlobMsg bad_meta = chunks[1];
        bad_meta.total_size += 1;
        CHECK(asm_.push_chunk(1, bad_meta, 12.5, &done) == BlobTransferAssembler::Status::Rejected);
        CHECK(asm_.push_chunk(1, chunks[3], 13.0, &done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.push_chunk(1, chunks[1], 14.0, &done) == BlobTransferAssembler::Status::Complete);
        CHECK(asm_.active_count() == 0 && done.data == blob && done.blob_hash64 == bh && done.sender_peer == 1 &&
              done.mod_id_hash == mhash);

        // Hash mismatch rejection (1 bit flipped in chunk 1).
        auto bad_chunks = chunks;
        bad_chunks[1].payload[42] ^= 0x80u;
        BlobTransferAssembler::CompletedBlob bad_done;
        CHECK(asm_.push_chunk(1, bad_chunks[0], 20.0, &bad_done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.push_chunk(1, bad_chunks[1], 20.1, &bad_done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.push_chunk(1, bad_chunks[2], 20.2, &bad_done) == BlobTransferAssembler::Status::InProgress);
        CHECK(asm_.push_chunk(1, bad_chunks[3], 20.3, &bad_done) == BlobTransferAssembler::Status::HashMismatch);
        CHECK(asm_.active_count() == 0 && bad_done.data.empty());

        // Max 8 MiB (256 * 32 KiB) blob boundary round-trip.
        {
            std::vector<uint8_t> big(kMaxBlobBytes);
            for (size_t i = 0; i < big.size(); i += 257)
                big[i] = (uint8_t)(i & 0xFFu);
            auto big_chunks = BlobTransferAssembler::split_blob(2, 0, mhash, big.data(), big.size());
            CHECK(big_chunks.size() == kMaxBlobChunks);
            BlobTransferAssembler::CompletedBlob big_done;
            for (size_t i = 0; i + 1 < big_chunks.size(); i++)
                CHECK(asm_.push_chunk(2, big_chunks[i], 30.0, &big_done) == BlobTransferAssembler::Status::InProgress);
            CHECK(asm_.push_chunk(2, big_chunks.back(), 30.5, &big_done) == BlobTransferAssembler::Status::Complete);
            CHECK(big_done.data.size() == kMaxBlobBytes && big_done.data == big);
        }

        // kMaxActiveBlobs = 8 cap + prune_stale(now, 30.0) + forget_peer.
        asm_.clear();
        for (uint64_t id = 1; id <= BlobTransferAssembler::kMaxActiveBlobs; id++) {
            ModBlobMsg p = chunks[0];
            p.blob_hash64 = 0xAA000000ull + id;
            uint8_t peer = (id <= 4) ? 1 : 2;
            CHECK(asm_.push_chunk(peer, p, 100.0 + (double)id) == BlobTransferAssembler::Status::InProgress);
        }
        CHECK(asm_.active_count() == BlobTransferAssembler::kMaxActiveBlobs);
        {
            ModBlobMsg extra = chunks[0];
            extra.blob_hash64 = 0xBB000001ull;
            CHECK(asm_.push_chunk(3, extra, 110.0) == BlobTransferAssembler::Status::Rejected);
        }
        // Peer 1 had 4 transfers at t=101..104; peer 2 had 4 transfers at t=105..108.
        // At now=133.0 with max_age=30.0 -> t=101, 102, 103 expire (3 pruned).
        CHECK(asm_.prune_stale(133.0, 30.0) == 3u && asm_.active_count() == 5u);
        // forget_peer(2) removes peer 2's 4 transfers, leaving peer 1's 1 transfer (t=104).
        CHECK(asm_.forget_peer(2) == 4u && asm_.active_count() == 1u);
        CHECK(asm_.forget_peer(1) == 1u && asm_.active_count() == 0u);
    }

    // 4. BlobTransferLimiter: 512 KiB/s sustained, 1 MiB burst per peer, isolated from gameplay ModNetLimiter.
    {
        BlobTransferLimiter blim;
        // Full 1 MiB burst = 32 x 32 KiB chunks at t=10.0.
        int ok = 0;
        for (int i = 0; i < 36; i++)
            ok += blim.allow(1, kMaxBlobChunkBytes, 10.0) ? 1 : 0;
        CHECK(ok == 32);
        CHECK(!blim.allow(1, 1, 10.0));
        // Peer 2 has full independent 1 MiB burst.
        CHECK(blim.allow(2, 1024 * 1024, 10.0));
        // After 1.0 s, 512 KiB (16 x 32 KiB chunks) refills for peer 1.
        int refill_ok = 0;
        for (int i = 0; i < 20; i++)
            refill_ok += blim.allow(1, kMaxBlobChunkBytes, 11.0) ? 1 : 0;
        CHECK(refill_ok == 16);
        // Single request > 1 MiB burst always rejected.
        CHECK(!blim.allow(3, 1024 * 1024 + 1, 20.0));
        CHECK(blim.stats().accepted_chunks == 49 && blim.stats().dropped_chunks == 10);
        blim.forget_peer(1);
        CHECK(blim.allow(1, 1024 * 1024, 11.0));
    }
}

static void test_paginated_manifest_and_limiter()
{
    printf("paginated MSG_MOD_MANIFEST (1..16 pages / 4,096 entries), ManifestPageAssembler, and ManifestPageLimiter\n");
    using namespace modsdk;
    using namespace wire::mods;

    auto make_entries = [](size_t count, const std::string& prefix) {
        std::vector<ModManifestEntry> out;
        out.reserve(count);
        for (size_t i = 0; i < count; i++) {
            ModManifestEntry e;
            e.id = prefix + ".mod_" + std::to_string(i);
            e.version = "1.0." + std::to_string(i % 100);
            e.kind = (uint8_t)ModKind::Package;
            e.tier = (uint8_t)(i % 3);
            e.content_hash64 = 0x10000000ull + (uint64_t)i;
            e.flags = EF_ENABLED | EF_LOADED;
            out.push_back(std::move(e));
        }
        return out;
    };

    // 1. Legacy v1.0 compatibility: packet without 12-byte trailer decodes with default pagination fields.
    {
        ModManifestMsg legacy_base;
        legacy_base.msg_flags = MF_COMPAT_OK;
        legacy_base.sender_peer = 1;
        legacy_base.mismatch_policy = (uint8_t)MismatchPolicy::Warn;
        legacy_base.diff_status = (uint8_t)OverallMatchStatus::Matched;
        legacy_base.required_count = 1;
        legacy_base.optional_count = 2;
        legacy_base.required_set_hash = 0xABCDEF0123456789ull;
        legacy_base.status_text = "legacy v1.0";
        legacy_base.entries = make_entries(3, "leg");

        // Manually serialize v1.0 wire bytes (no trailing pagination fields).
        net::Writer w_v10;
        w_v10.u8(legacy_base.msg_flags);
        w_v10.u8(legacy_base.sender_peer);
        w_v10.u8(legacy_base.mismatch_policy);
        w_v10.u8(legacy_base.diff_status);
        w_v10.u16(legacy_base.mod_proto_ver);
        w_v10.u16(legacy_base.required_count);
        w_v10.u16(legacy_base.optional_count);
        put_u64(w_v10, legacy_base.required_set_hash);
        put_bounded_str8(w_v10, legacy_base.status_text, kMaxStatusTextLen);
        w_v10.u16((uint16_t)legacy_base.entries.size());
        for (const auto& e : legacy_base.entries)
            e.write(w_v10);

        // v1.1 writer on default single-page message produces identical v1.0 bytes!
        net::Writer w_v11;
        legacy_base.write(w_v11);
        CHECK(w_v11.data == w_v10.data);

        net::Reader r(w_v10.data.data(), w_v10.data.size());
        ModManifestMsg decoded;
        CHECK(decoded.read(r) && r.left() == 0);
        CHECK(decoded.page_index == 0 && decoded.page_count == 1 && decoded.total_entries == 3 &&
              decoded.manifest_seq == 0 && decoded.entries == legacy_base.entries);

        // Single-page fast path in ManifestPageAssembler.
        ManifestPageAssembler pasm;
        ManifestPageAssembler::CompletedManifest done;
        CHECK(pasm.push_page(1, decoded, &done) == ManifestPageAssembler::Status::Complete);
        CHECK(!pasm.has_pending(1) && done.entries == legacy_base.entries && done.status_text == "legacy v1.0");
    }

    // 2. 4-page 800-modpack pagination + wire round-trip + out-of-order + duplicate + seq reset.
    {
        ModManifestMsg full;
        full.msg_flags = MF_HAS_DIFF | MF_COMPAT_OK;
        full.sender_peer = 2;
        full.mismatch_policy = (uint8_t)MismatchPolicy::Strict;
        full.diff_status = (uint8_t)OverallMatchStatus::OptionalDiffs;
        full.required_count = 200;
        full.optional_count = 600;
        full.required_set_hash = 0x5566778899AABBCCull;
        full.status_text = "800-modpack";
        full.entries = make_entries(800, "pack");

        auto pages = ManifestPageAssembler::paginate(full, /*manifest_seq=*/42);
        CHECK(pages.size() == 4);
        CHECK(pages[0].entries.size() == 256 && pages[1].entries.size() == 256 && pages[2].entries.size() == 256 &&
              pages[3].entries.size() == 32);

        // Wire round-trip every page, and verify partial trailer truncations fail while exact v1.0 prefix parses.
        std::vector<ModManifestMsg> rx_pages;
        for (size_t i = 0; i < pages.size(); i++) {
            net::Writer w;
            pages[i].write(w);
            CHECK(pages[i].has_pagination_trailer());
            net::Reader r(w.data.data(), w.size());
            ModManifestMsg dec;
            CHECK(dec.read(r) && dec == pages[i] && r.left() == 0);
            // Truncated pagination trailer (1..11 bytes remaining) MUST fail!
            for (size_t cut = 1; cut < ModManifestMsg::kPaginationTrailerBytes; cut++) {
                net::Reader rc(w.data.data(), w.size() - cut);
                ModManifestMsg bad;
                CHECK(!bad.read(rc));
            }
            rx_pages.push_back(std::move(dec));
        }

        // Reassemble out of order: page 2, page 0, duplicate page 2, page 3, page 1.
        ManifestPageAssembler pasm;
        ManifestPageAssembler::CompletedManifest done;
        CHECK(pasm.push_page(2, rx_pages[2], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.has_pending(2));
        CHECK(pasm.push_page(2, rx_pages[0], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.push_page(2, rx_pages[2], &done) == ManifestPageAssembler::Status::Duplicate);
        // Mismatched page_count for same manifest_seq is rejected without breaking assembly.
        ModManifestMsg bad_pc = rx_pages[1];
        bad_pc.page_count = 5;
        CHECK(pasm.push_page(2, bad_pc, &done) == ManifestPageAssembler::Status::Rejected);
        CHECK(pasm.push_page(2, rx_pages[3], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.push_page(2, rx_pages[1], &done) == ManifestPageAssembler::Status::Complete);
        CHECK(!pasm.has_pending(2) && done.entries.size() == 800 && done.entries == full.entries &&
              done.manifest_seq == 42 && done.status_text == "800-modpack" &&
              done.required_set_hash == full.required_set_hash);

        // New manifest_seq resets an in-progress older sequence cleanly.
        CHECK(pasm.push_page(2, rx_pages[0], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.push_page(2, rx_pages[1], &done) == ManifestPageAssembler::Status::InProgress);
        ModManifestMsg newer = full;
        newer.status_text = "seq-43-update";
        newer.entries = make_entries(300, "new");
        auto new_pages = ManifestPageAssembler::paginate(newer, /*manifest_seq=*/43);
        CHECK(new_pages.size() == 2);
        CHECK(pasm.push_page(2, new_pages[1], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.push_page(2, new_pages[0], &done) == ManifestPageAssembler::Status::Complete);
        CHECK(done.manifest_seq == 43 && done.entries.size() == 300 && done.entries == newer.entries &&
              done.status_text == "seq-43-update");

        // forget_peer clears pending state.
        CHECK(pasm.push_page(3, rx_pages[0], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.has_pending(3));
        pasm.forget_peer(3);
        CHECK(!pasm.has_pending(3));
    }

    // 3. Max 16-page 4,096-entry manifest + >16 page / invalid trailer rejection.
    {
        ModManifestMsg big;
        big.sender_peer = 1;
        big.entries = make_entries(kMaxManifestTotalEntries, "max");
        auto pages16 = ManifestPageAssembler::paginate(big, 7);
        CHECK(pages16.size() == kMaxManifestPages);
        ManifestPageAssembler pasm;
        ManifestPageAssembler::CompletedManifest done;
        for (size_t i = 0; i + 1 < pages16.size(); i++)
            CHECK(pasm.push_page(1, pages16[i], &done) == ManifestPageAssembler::Status::InProgress);
        CHECK(pasm.push_page(1, pages16.back(), &done) == ManifestPageAssembler::Status::Complete);
        CHECK(done.entries.size() == kMaxManifestTotalEntries && done.entries[4095].id == "max.mod_4095");

        auto check_bad_trailer = [&](uint16_t pi, uint16_t pc, uint32_t tot) {
            ModManifestMsg m;
            m.entries = make_entries(2, "bad");
            m.page_index = pi;
            m.page_count = pc;
            m.total_entries = tot;
            m.manifest_seq = 1;
            net::Writer w;
            m.write(w);
            net::Reader r(w.data.data(), w.size());
            ModManifestMsg out;
            CHECK(!out.read(r));
        };
        check_bad_trailer(0, 0, 2);                               // page_count == 0
        check_bad_trailer(0, (uint16_t)(kMaxManifestPages + 1), 4096); // page_count == 17 (> 16)
        check_bad_trailer(2, 2, 300);                             // page_index >= page_count
        check_bad_trailer(0, 16, kMaxManifestTotalEntries + 1);   // total_entries == 4097 (> 4096)
        check_bad_trailer(0, 2, 1);                               // total_entries < entries.size()
    }

    // 4. ManifestPageLimiter: full 16-page connect + 16-page ACK burst (32 pages in 1 tick) + headroom (40 burst),
    //    flood blocked on 41st, 20 pages / 5s refill.
    {
        ManifestPageLimiter plim;
        // Full 16-page connect + 16-page ACK = 32 pages in 1 tick NEVER dropped!
        for (int i = 0; i < (int)(2u * kMaxManifestPages); i++)
            CHECK(plim.allow(1, 1.0));
        // Remaining 8 tokens of 40-page burst succeed; 41st blocked!
        for (int i = 0; i < 8; i++)
            CHECK(plim.allow(1, 1.0));
        CHECK(!plim.allow(1, 1.0));
        // Peer 2 isolated.
        CHECK(plim.allow(2, 1.0));
        // After 1.0 s at 4 pages/s (20/5s), 4 pages pass, 5th blocked.
        for (int i = 0; i < 4; i++)
            CHECK(plim.allow(1, 2.0));
        CHECK(!plim.allow(1, 2.0));
        plim.forget_peer(1);
        CHECK(plim.allow(1, 2.0));
    }
}

static void test_sync_v11_payloads_and_stores()
{
    printf("SYNC_PUPPET_EXT/OBJECT_OP/CREATION_SIDECAR payloads, WorldObjectStore, CreationSidecarRegistry, world file keys\n");
    using namespace modsdk;
    using namespace wire::mods;

    const float nan_f = std::numeric_limits<float>::quiet_NaN();
    const float inf_f = std::numeric_limits<float>::infinity();

    // 1. PuppetExtPayload wire round-trip + ModSyncMsg wrapping + negative bounds.
    {
        PuppetExtPayload p;
        p.player_id = 2;
        p.pose_flags = 0xA5A500FFu;
        p.extra[0] = 1.25f;
        p.extra[1] = -3.5f;
        p.extra[2] = 0.75f;
        p.state_id = 0x12345678u;
        p.custom.assign(kMaxPuppetCustomBytes, 0x3Cu);
        CHECK(p.valid_for_send());

        auto bytes = p.encode();
        CHECK(bytes.size() == kMaxPuppetExtBytes); // 22 + 42 == 64 B exact cap
        PuppetExtPayload got;
        CHECK(got.decode(bytes) && got == p);

        // Wrap in ModSyncMsg(SYNC_PUPPET_EXT).
        ModSyncMsg sm;
        sm.subkind = SYNC_PUPPET_EXT;
        sm.mod_id_hash = mod_id_hash("author.wings");
        sm.target_net_id = 2;
        sm.key = "puppet";
        sm.value = bytes;
        sm.seq = 12;
        CHECK(sm.valid_for_send());
        net::Writer w;
        sm.write(w);
        net::Reader r(w.data.data(), w.size());
        ModSyncMsg sm_got;
        CHECK(sm_got.read(r) && sm_got == sm);

        for (size_t cut = 0; cut < bytes.size(); cut++) {
            PuppetExtPayload bad;
            CHECK(!bad.decode(bytes.data(), cut));
        }
        // NaN / Inf rejected.
        for (float bad_v : {nan_f, inf_f, -inf_f}) {
            PuppetExtPayload pf = p;
            pf.extra[1] = bad_v;
            CHECK(!pf.valid_for_send());
            auto b = pf.encode();
            PuppetExtPayload out;
            CHECK(!out.decode(b));
        }
        // Custom > 42 B rejected on wire.
        {
            net::Writer wb;
            wb.u8(0);
            wb.u32(0);
            wb.f32(0.f);
            wb.f32(0.f);
            wb.f32(0.f);
            wb.u32(0);
            wb.u8((uint8_t)(kMaxPuppetCustomBytes + 1));
            std::vector<uint8_t> junk(kMaxPuppetCustomBytes + 1, 1);
            wb.raw(junk.data(), junk.size());
            PuppetExtPayload out;
            CHECK(!out.decode(wb.data));
        }
    }

    // 2. WorldObjectPayload wire round-trip (full 64-bit object_id & 32-bit flags) + negative bounds.
    {
        for (uint8_t op : {OBJ_OP_SPAWN, OBJ_OP_UPDATE, OBJ_OP_REMOVE, OBJ_OP_SNAPSHOT_END}) {
            WorldObjectPayload o;
            o.op = op;
            o.owner_peer = 1;
            o.flags = 0xABCD1234u;
            o.object_id = (op == OBJ_OP_SNAPSHOT_END) ? 0ull : 0x0123456789ABCDEFull;
            o.planet_id = 0x40001234u;
            o.type_id = 0x99887766u;
            o.model_instance = 0x11111111u;
            o.model_type = 0x2B978C46u;
            o.model_group = 0x40626200u;
            o.pos[0] = 10.f;
            o.pos[1] = 20.f;
            o.pos[2] = -30.f;
            o.rot[0] = 0.f;
            o.rot[1] = 0.f;
            o.rot[2] = 0.f;
            o.rot[3] = 1.f;
            o.scale = 1.5f;
            o.revision = 9;
            if (op == OBJ_OP_SPAWN || op == OBJ_OP_UPDATE)
                o.custom_data.assign(kMaxWorldObjectCustomBytes, 0x7Eu);
            CHECK(o.valid_for_send());

            auto bytes = o.encode();
            CHECK(bytes.size() <= kMaxObjectOpBytes);
            WorldObjectPayload got;
            CHECK(got.decode(bytes) && got == o);

            for (size_t cut = 0; cut < bytes.size(); cut++) {
                WorldObjectPayload bad;
                CHECK(!bad.decode(bytes.data(), cut));
            }
        }
        // Negative cases: invalid op, zero object_id on SPAWN, negative scale, NaN pos, > 512 B custom, custom on REMOVE.
        {
            WorldObjectPayload o;
            o.op = 4;
            o.object_id = 1;
            CHECK(!o.valid_for_send());
            WorldObjectPayload out;
            CHECK(!out.decode(o.encode()));
        }
        {
            WorldObjectPayload o;
            o.op = OBJ_OP_SPAWN;
            o.object_id = 0;
            CHECK(!o.valid_for_send());
            WorldObjectPayload out;
            CHECK(!out.decode(o.encode()));
        }
        {
            WorldObjectPayload o;
            o.op = OBJ_OP_SPAWN;
            o.object_id = 1;
            o.scale = -0.1f;
            CHECK(!o.valid_for_send());
            WorldObjectPayload out;
            CHECK(!out.decode(o.encode()));
        }
        {
            WorldObjectPayload o;
            o.op = OBJ_OP_SPAWN;
            o.object_id = 1;
            o.pos[2] = nan_f;
            CHECK(!o.valid_for_send());
            WorldObjectPayload out;
            CHECK(!out.decode(o.encode()));
        }
        {
            net::Writer wb;
            WorldObjectPayload o;
            o.op = OBJ_OP_REMOVE;
            o.object_id = 5;
            o.write(wb);
            // Overwrite trailing u16 custom_len=0 with 2 and append 2 bytes -> must reject!
            wb.data[wb.size() - 2] = 2;
            wb.data[wb.size() - 1] = 0;
            wb.u8(0xAA);
            wb.u8(0xBB);
            WorldObjectPayload out;
            CHECK(!out.decode(wb.data));
        }
    }

    // 3. CreationSidecarPayload wire round-trip + negative bounds.
    {
        CreationSidecarPayload s;
        s.creation_instance = 0xCAFEBABEu;
        s.creation_type = 0x2B978C46u;
        s.creation_group = 0x40626200u;
        s.blob_hash64 = 0x1122334455667788ull;
        s.blob_size = 65536;
        s.revision = 3;
        s.flags = SIDECAR_FLAG_HAS_BLOB;
        s.mime_or_tag = "json.v1";
        s.metadata.assign(kMaxCreationSidecarMetaBytes, 0x42u);
        CHECK(s.valid_for_send());

        auto bytes = s.encode();
        CHECK(bytes.size() <= kMaxCreationSidecarBytes);
        CreationSidecarPayload got;
        CHECK(got.decode(bytes) && got == s);

        // Wrap in ModSyncMsg(SYNC_CREATION_SIDECAR).
        ModSyncMsg sm;
        sm.subkind = SYNC_CREATION_SIDECAR;
        sm.mod_id_hash = mod_id_hash("author.sidecar");
        sm.key = "sidecar";
        sm.value = bytes;
        CHECK(sm.valid_for_send());
        net::Writer w;
        sm.write(w);
        net::Reader r(w.data.data(), w.size());
        ModSyncMsg sm_got;
        CHECK(sm_got.read(r) && sm_got == sm);

        // Negative cases: zero creation_instance, HAS_BLOB with hash==0, blob_size > 8MiB, metadata > 8192 B.
        {
            CreationSidecarPayload b = s;
            b.creation_instance = 0;
            CHECK(!b.valid_for_send());
            CreationSidecarPayload out;
            CHECK(!out.decode(b.encode()));
        }
        {
            CreationSidecarPayload b = s;
            b.blob_hash64 = 0;
            CHECK(!b.valid_for_send());
            CreationSidecarPayload out;
            CHECK(!out.decode(b.encode()));
        }
        {
            CreationSidecarPayload b = s;
            b.blob_size = kMaxBlobBytes + 1;
            CHECK(!b.valid_for_send());
            CreationSidecarPayload out;
            CHECK(!out.decode(b.encode()));
        }
        {
            net::Writer wb;
            CreationSidecarPayload b = s;
            b.metadata.clear();
            b.write(wb);
            uint16_t over = (uint16_t)(kMaxCreationSidecarMetaBytes + 1);
            wb.data[wb.size() - 2] = (uint8_t)(over & 0xFFu);
            wb.data[wb.size() - 1] = (uint8_t)(over >> 8);
            wb.data.resize(wb.size() + over, 0x11u);
            CreationSidecarPayload out;
            CHECK(!out.decode(wb.data));
        }
    }

    // 4. WorldObjectStore: upsert/update/remove/planet-filter/4096-cap/16384-total/clear.
    {
        WorldObjectStore store;
        const uint32_t m1 = mod_id_hash("mod.world1");
        const uint32_t m2 = mod_id_hash("mod.world2");

        WorldObjectRecord r1;
        r1.mod_id_hash = m1;
        r1.object_id = 0x000001230000000Aull;
        r1.owner_peer = 0u;
        r1.flags = 0xF00D0001u;
        r1.planet_id = 0x100u;
        r1.pos[0] = 5.f;
        r1.scale = 2.f;
        r1.custom_data = {1, 2, 3};
        CHECK(store.upsert(r1));
        CHECK(store.total_count() == 1 && store.mod_count(m1) == 1);
        CHECK(store.peer_count(m1, 0u) == 1 && store.non_host_count(m1) == 0);

        // Update in place.
        r1.pos[0] = 9.f;
        r1.revision = 2;
        CHECK(store.upsert(r1) && store.total_count() == 1);
        WorldObjectRecord got;
        CHECK(store.get(m1, 0x000001230000000Aull, got) && got.pos[0] == 9.f && got.revision == 2 &&
              got.flags == 0xF00D0001u);

        // Second object on another planet (owned by Guest 1) and another mod on planet 0x100.
        WorldObjectRecord r2 = r1;
        r2.object_id = 0x0000012300000014ull;
        r2.owner_peer = 1u;
        r2.planet_id = 0x200u;
        CHECK(store.upsert(r2));
        CHECK(store.peer_count(m1, 1u) == 1 && store.non_host_count(m1) == 1);
        WorldObjectRecord r3 = r1;
        r3.mod_id_hash = m2;
        r3.object_id = 10ull;
        r3.planet_id = 0x100u;
        CHECK(store.upsert(r3));

        CHECK(store.list_by_planet(0x100u).size() == 2);
        CHECK(store.list_by_planet(0x100u, m1).size() == 1);
        CHECK(store.list_by_planet(0x200u).size() == 1);
        CHECK(store.snapshot_all().size() == 3 && store.snapshot_all(m1).size() == 2);

        // Reject invalid records (zero ids, > 512 B custom, NaN, negative scale).
        WorldObjectRecord bad = r1;
        bad.custom_data.assign(WorldObjectStore::kMaxCustomBytes + 1, 0);
        CHECK(!store.upsert(bad));
        bad = r1;
        bad.object_id = 0;
        CHECK(!store.upsert(bad));
        bad = r1;
        bad.scale = -1.f;
        CHECK(!store.upsert(bad));
        bad = r1;
        bad.pos[0] = nan_f;
        CHECK(!store.upsert(bad));

        // Remove & clear_mod.
        CHECK(store.remove(m1, 0x0000012300000014ull) && !store.remove(m1, 0x0000012300000014ull));
        CHECK(store.peer_count(m1, 1u) == 0 && store.non_host_count(m1) == 0);
        CHECK(store.clear_mod(m1) == 1 && store.mod_count(m1) == 0 && store.total_count() == 1);
        store.clear_all();
        CHECK(store.total_count() == 0);

        // Cap enforcement: kMaxPerMod = 4096 and kMaxTotal = 16384.
        for (uint32_t i = 1; i <= WorldObjectStore::kMaxPerMod; i++) {
            WorldObjectRecord o;
            o.mod_id_hash = m1;
            o.object_id = i;
            o.planet_id = i % 4;
            CHECK(store.upsert(o));
        }
        CHECK(store.mod_count(m1) == WorldObjectStore::kMaxPerMod);
        // 4097th new object for m1 MUST fail!
        {
            WorldObjectRecord over;
            over.mod_id_hash = m1;
            over.object_id = (uint32_t)(WorldObjectStore::kMaxPerMod + 1);
            CHECK(!store.upsert(over));
            // Updating an existing object at the cap still succeeds!
            over.object_id = 1;
            over.revision = 99;
            CHECK(store.upsert(over));
        }
        // Fill 3 more mods to reach kMaxTotal = 16384 (4 * 4096), then 5th mod MUST fail!
        for (uint32_t m = 2; m <= 4; m++) {
            uint32_t mh = mod_id_hash("mod.cap_" + std::to_string(m));
            for (uint32_t i = 1; i <= WorldObjectStore::kMaxPerMod; i++) {
                WorldObjectRecord o;
                o.mod_id_hash = mh;
                o.object_id = i;
                CHECK(store.upsert(o));
            }
        }
        CHECK(store.total_count() == WorldObjectStore::kMaxTotal);
        {
            WorldObjectRecord over_tot;
            over_tot.mod_id_hash = mod_id_hash("mod.cap_5");
            over_tot.object_id = 1;
            CHECK(!store.upsert(over_tot));
        }
    }

    // 5. CreationSidecarRegistry: set/get/overwrite/8KiB-cap/2048-cap/clear.
    {
        CreationSidecarRegistry reg;
        const uint32_t m1 = mod_id_hash("mod.sidecar1");
        const uint32_t m2 = mod_id_hash("mod.sidecar2");

        CreationSidecarRecord c1;
        c1.mod_id_hash = m1;
        c1.creation_instance = 0x1001u;
        c1.creation_type = 0x2B978C46u;
        c1.creation_group = 0x40626200u;
        c1.blob_hash64 = 0xABCD1234ull;
        c1.blob_size = 1024;
        c1.flags = SIDECAR_FLAG_HAS_BLOB;
        c1.mime_or_tag = "meta";
        c1.metadata.assign(CreationSidecarRegistry::kMaxMetaBytes, 0x5Au);
        CHECK(reg.set(c1) && reg.total_count() == 1 && reg.mod_count(m1) == 1);

        // Overwrite existing entry.
        c1.revision = 5;
        c1.metadata = {9, 8, 7};
        CHECK(reg.set(c1) && reg.total_count() == 1);
        CreationSidecarRecord got;
        CHECK(reg.get(m1, 0x1001u, 0x40626200u, got) && got.revision == 5 && got.metadata == std::vector<uint8_t>({9, 8, 7}));

        // Same creation_instance with different creation_group or different mod is distinct.
        CreationSidecarRecord c2 = c1;
        c2.creation_group = 0x40626201u;
        CHECK(reg.set(c2) && reg.mod_count(m1) == 2);
        CreationSidecarRecord c3 = c1;
        c3.mod_id_hash = m2;
        CHECK(reg.set(c3) && reg.list_for_mod(m1).size() == 2 && reg.list_for_mod(m2).size() == 1);

        // > 8192 B metadata rejected.
        CreationSidecarRecord over_meta = c1;
        over_meta.metadata.assign(CreationSidecarRegistry::kMaxMetaBytes + 1, 0xFFu);
        CHECK(!reg.set(over_meta));

        CHECK(reg.remove_mod(m1) == 2 && reg.mod_count(m1) == 0 && reg.total_count() == 1);
        reg.clear_all();
        CHECK(reg.total_count() == 0);

        // kMaxPerMod = 2048 cap enforcement.
        for (uint32_t i = 1; i <= CreationSidecarRegistry::kMaxPerMod; i++) {
            CreationSidecarRecord r;
            r.mod_id_hash = m1;
            r.creation_instance = i;
            r.creation_group = 0x40626200u;
            CHECK(reg.set(r));
        }
        CHECK(reg.mod_count(m1) == CreationSidecarRegistry::kMaxPerMod);
        CreationSidecarRecord extra;
        extra.mod_id_hash = m1;
        extra.creation_instance = (uint32_t)(CreationSidecarRegistry::kMaxPerMod + 1);
        extra.creation_group = 0x40626200u;
        CHECK(!reg.set(extra));
        // Overwrite existing at cap succeeds; another mod succeeds.
        extra.creation_instance = 1;
        extra.revision = 77;
        CHECK(reg.set(extra));
        extra.mod_id_hash = m2;
        extra.creation_instance = 1;
        CHECK(reg.set(extra));
    }

    // 6. is_safe_world_file_key path traversal, trailing dot/space, & Windows device name rejection tests.
    {
        CHECK(is_safe_world_file_key("a"));
        CHECK(is_safe_world_file_key("world_state-01.bin"));
        CHECK(is_safe_world_file_key("ABC.def_123-xyz"));
        CHECK(is_safe_world_file_key("console.bin"));
        CHECK(is_safe_world_file_key("com0.bin"));
        CHECK(is_safe_world_file_key("com10.bin"));
        CHECK(is_safe_world_file_key(std::string(64, 'k')));

        CHECK(!is_safe_world_file_key(""));
        CHECK(!is_safe_world_file_key("."));
        CHECK(!is_safe_world_file_key(".."));
        CHECK(!is_safe_world_file_key("../secret"));
        CHECK(!is_safe_world_file_key("..\\secret"));
        CHECK(!is_safe_world_file_key("a..b"));
        CHECK(!is_safe_world_file_key("a/b"));
        CHECK(!is_safe_world_file_key("a\\b"));
        CHECK(!is_safe_world_file_key("/etc/passwd"));
        CHECK(!is_safe_world_file_key("\\windows\\win.ini"));
        CHECK(!is_safe_world_file_key("C:"));
        CHECK(!is_safe_world_file_key("C:file.bin"));
        CHECK(!is_safe_world_file_key("C:\\file.bin"));
        CHECK(!is_safe_world_file_key("stream:ads"));
        CHECK(!is_safe_world_file_key("has space.bin"));
        CHECK(!is_safe_world_file_key("bad*name"));
        CHECK(!is_safe_world_file_key("bad."));
        CHECK(!is_safe_world_file_key("bad "));
        CHECK(!is_safe_world_file_key("CON"));
        CHECK(!is_safe_world_file_key("con"));
        CHECK(!is_safe_world_file_key("Prn.bin"));
        CHECK(!is_safe_world_file_key("AUX"));
        CHECK(!is_safe_world_file_key("nul.bin"));
        CHECK(!is_safe_world_file_key("com1.dat"));
        CHECK(!is_safe_world_file_key("COM9"));
        CHECK(!is_safe_world_file_key("lpt1"));
        CHECK(!is_safe_world_file_key("LPT9.bin"));
        CHECK(!is_safe_world_file_key(std::string(65, 'k')));
        std::string with_nul = "abc";
        with_nul.push_back('\0');
        with_nul += "def";
        CHECK(!is_safe_world_file_key(with_nul));
    }

    // 7. Zero-ABI-break @claim: query parser and case-insensitive claim matching.
    {
        CHECK(!is_valid_mod_id("@claim:compathub.yield.all"));
        CHECK(is_claim_query("@claim:compathub.yield.sporeeat-spainter"));
        CHECK(is_claim_query("@claim:"));
        CHECK(!is_claim_query("example.hello_coop"));
        CHECK(!is_claim_query("sporecoop.compathub"));
        CHECK(!is_claim_query("@other:foo"));

        std::string claim;
        CHECK(parse_claim_query("@claim:compathub.yield.sporeeat-spainter", claim));
        CHECK(claim == "compathub.yield.sporeeat-spainter");
        CHECK(parse_claim_query("@claim:GA.Checkpoints", claim));
        CHECK(claim == "ga.checkpoints");
        CHECK(parse_claim_query("@claim:compathub.yield.*", claim));
        CHECK(claim == "compathub.yield.*");
        CHECK(parse_claim_query("@claim:" + std::string(128, 'a'), claim));
        CHECK(claim.size() == 128u);

        CHECK(!parse_claim_query("@claim:", claim));
        CHECK(!parse_claim_query("@claim:" + std::string(129, 'a'), claim));
        CHECK(!parse_claim_query("@claim:has space", claim));
        CHECK(!parse_claim_query("@claim:bad\nline", claim));
        CHECK(!parse_claim_query("example.hello_coop", claim));

        CHECK(claim_equals_ci("GA.Checkpoints", "ga.checkpoints"));
        CHECK(claim_equals_ci("  compathub.yield.all  ", "COMPATHUB.YIELD.ALL"));
        CHECK(!claim_equals_ci("ga.checkpoints", "ga.overhaul"));
    }
}

static void test_wave6c_audit_fixes()
{
    printf("wave 6c sdk core audit regression tests (P0-2..P0-6, P1-3..P1-9, P1-16, P1-22, P1-27)\n");
    using namespace modsdk;

    // 1. P0-2: StoreCacheBinding prevents World A cache from hydrating/leaking into World B.
    {
        StoreCacheBinding bind;
        using Act = StoreCacheBinding::HydrateAction;

        // Open World A
        CHECK(bind.decide_hydrate(true, 1u, "slot0/PlanetA", false) == Act::ClearAndLoad);
        bind.commit_hydrated(1u, "slot0/PlanetA");
        CHECK(bind.can_save_to("slot0/PlanetA"));
        CHECK(!bind.can_save_to("slot1/PlanetB"));
        CHECK(bind.decide_hydrate(true, 1u, "slot0/PlanetA", false) == Act::None);

        // Early kWorldChange fires while store::world() is still World A: must block stale rehydration & saves.
        bind.on_world_change();
        CHECK(!bind.can_save_to("slot0/PlanetA"));
        CHECK(!bind.can_save_to("slot1/PlanetB"));
        CHECK(bind.decide_hydrate(true, 1u, "slot0/PlanetA", false) == Act::None);

        // After store::tick opens World B and modsdk::tick calls on_tick_ready(): clears & hydrates B.
        bind.on_tick_ready();
        CHECK(bind.decide_hydrate(true, 2u, "slot1/PlanetB", false) == Act::ClearAndLoad);
        bind.commit_hydrated(2u, "slot1/PlanetB");
        CHECK(bind.can_save_to("slot1/PlanetB"));
        CHECK(!bind.can_save_to("slot0/PlanetA"));

        // Direct store_opened_cb switch from bound World B to World C must ClearAndLoad (never merge B into C).
        CHECK(bind.decide_hydrate(true, 3u, "slot2/PlanetC", true) == Act::ClearAndLoad);
        bind.commit_hydrated(3u, "slot2/PlanetC");
        CHECK(bind.can_save_to("slot2/PlanetC"));
        CHECK(!bind.can_save_to("slot1/PlanetB"));

        // Menu closure unbinds and clears cache.
        CHECK(bind.decide_hydrate(false, 3u, "", false) == Act::ClearClosed);
        bind.commit_closed();
        CHECK(!bind.can_save_to("slot2/PlanetC"));
        CHECK(bind.decide_hydrate(false, 3u, "", false) == Act::None);

        // BUG-1499 first-save path on fresh unbound world: preserves unbound writes when store_opened_cb runs.
        bind.on_world_change();
        bind.on_tick_ready();
        CHECK(bind.decide_hydrate(false, 0u, "", false) == Act::None);
        CHECK(bind.decide_hydrate(true, 4u, "slot3/BrandNew", true) == Act::MergeUnbound);
        bind.commit_hydrated(4u, "slot3/BrandNew");
        CHECK(bind.can_save_to("slot3/BrandNew"));

        // Early store_opened_cb immediately after kWorldChange (before tick) clears and loads new world cleanly.
        bind.on_world_change();
        CHECK(bind.decide_hydrate(true, 5u, "slot4/ImmediateSave", true) == Act::ClearAndLoad);
        bind.commit_hydrated(5u, "slot4/ImmediateSave");
        CHECK(bind.can_save_to("slot4/ImmediateSave"));
    }

    // 2. P0-3: Effective runtime activation for Strict compatibility manifests.
    {
        CHECK(is_runtime_active_for_manifest(false, true));   // loaded mod stays in manifest even if toggled off
        CHECK(!is_runtime_active_for_manifest(false, false)); // unloaded mod excluded
        CHECK(!is_runtime_active_for_manifest(true, true));   // external metadata info excluded
        CHECK(!is_runtime_active_for_manifest(true, false));
    }

    // 3. P0-5: Strict handshake checks BOTH required_count AND required_set_hash (even when required_count == 0).
    {
        wire::mods::ModManifestEntry asset_mod;
        asset_mod.id = "demo.asset";
        asset_mod.version = "1.0.0";
        asset_mod.kind = (uint8_t)ModKind::SdkDll;
        asset_mod.tier = (uint8_t)ModTier::AssetCompat;
        asset_mod.content_hash64 = 0x12345678ull;
        asset_mod.flags = wire::mods::EF_ENABLED | wire::mods::EF_LOADED;

        PropAuditEntry host_audit{0x02B9F662u, 0x1001u, 0x55AAu, {1, 0, 0, 0}};
        PropAuditEntry peer_audit_same{0x02B9F662u, 0x1001u, 0x55AAu, {1, 0, 0, 0}};
        PropAuditEntry peer_audit_diff{0x02B9F662u, 0x1001u, 0x55AAu, {2, 0, 0, 0}};

        auto d_host_audited = build_handshake_digest({asset_mod}, MismatchPolicy::Strict, {host_audit});
        auto d_peer_same = build_handshake_digest({asset_mod}, MismatchPolicy::Strict, {peer_audit_same});
        auto d_peer_diff = build_handshake_digest({asset_mod}, MismatchPolicy::Strict, {peer_audit_diff});
        auto d_vanilla = build_handshake_digest({}, MismatchPolicy::Strict, {});

        CHECK(d_host_audited.required_count == 0 && d_host_audited.required_set_hash != 0);
        CHECK(d_peer_same.required_count == 0 && d_peer_same.required_set_hash == d_host_audited.required_set_hash);
        CHECK(d_peer_diff.required_count == 0 && d_peer_diff.required_set_hash != d_host_audited.required_set_hash);
        CHECK(d_vanilla.required_count == 0 && d_vanilla.required_set_hash == 0);

        std::string why;
        // Differing gameplay property audits with required_count == 0 MUST be rejected!
        CHECK(!evaluate_strict_handshake(d_host_audited, true, d_peer_diff, why) && !why.empty());
        // Matching gameplay property audits with required_count == 0 MUST pass.
        why.clear();
        CHECK(evaluate_strict_handshake(d_host_audited, true, d_peer_same, why));
        // Legacy vanilla peer rejected when local has audited gameplay overrides (required_set_hash != 0).
        why.clear();
        CHECK(!evaluate_strict_handshake(d_host_audited, false, net::ModHandshakeDigest{}, why) && !why.empty());
        // Legacy vanilla peer accepted ONLY when local has required_count == 0 && required_set_hash == 0.
        why.clear();
        CHECK(evaluate_strict_handshake(d_vanilla, false, net::ModHandshakeDigest{}, why));
        // Vanilla host rejects capable peer that has gameplay property overrides (required_count == 0, hash != 0).
        why.clear();
        CHECK(!evaluate_strict_handshake(d_vanilla, true, d_peer_diff, why) && !why.empty());
    }

    // 4. P0-6: Consistent max version length <= 31 bytes (zero wire / ScModQueryInfo truncation).
    {
        const std::string v31 = "1.0.0+" + std::string(25, 'a');
        const std::string v32 = "1.0.0+" + std::string(26, 'a');
        const std::string v38 = "1.0.0+" + std::string(32, 'a');
        CHECK(v31.size() == kMaxModVersionLen);
        CHECK(is_valid_mod_version(v31));
        CHECK(!is_valid_mod_version(v32));
        CHECK(!is_valid_mod_version(v38));
        CHECK(!is_valid_mod_version(""));
        CHECK(!is_valid_mod_version("not-a-semver"));

        ModManifest mf;
        std::string err;
        const std::string j31 =
            "{\"id\":\"demo.ver31\",\"name\":\"V31\",\"version\":\"" + v31 + "\",\"kind\":\"sdk_dll\",\"entry\":\"a.dll\"}";
        const std::string j32 =
            "{\"id\":\"demo.ver32\",\"name\":\"V32\",\"version\":\"" + v32 + "\",\"kind\":\"sdk_dll\",\"entry\":\"a.dll\"}";
        const std::string j38 =
            "{\"id\":\"demo.ver38\",\"name\":\"V38\",\"version\":\"" + v38 + "\",\"kind\":\"sdk_dll\",\"entry\":\"a.dll\"}";
        CHECK(parse_mod_json(j31, mf, &err) && mf.version == v31);
        CHECK(!parse_mod_json(j32, mf, &err) && !err.empty());
        CHECK(!parse_mod_json(j38, mf, &err) && !err.empty());

        // Wire round-trip + Strict diff for max valid 31-byte version has zero truncation and matches cleanly.
        wire::mods::ModManifestEntry e;
        e.id = "demo.ver31";
        e.version = v31;
        e.kind = (uint8_t)ModKind::SdkDll;
        e.tier = (uint8_t)ModTier::GameplaySync;
        e.content_hash64 = 0xCAFEBABEull;
        e.flags = wire::mods::EF_ENABLED | wire::mods::EF_LOADED;
        net::Writer w;
        e.write(w);
        net::Reader r(w.data.data(), w.size());
        wire::mods::ModManifestEntry decoded;
        CHECK(decoded.read(r) && decoded.version == v31);
        auto rep = compute_mod_diff({e}, {decoded}, MismatchPolicy::Strict);
        CHECK(rep.allow_join && rep.overall_status == OverallMatchStatus::Matched);

        // ModInfo.xml oversized version falls back cleanly to "1.0.0".
        SporeModXmlInfo xi;
        xi.unique_id = "longver_mod";
        xi.display_name = "Long Ver";
        xi.version = v38;
        ModManifest conv = modinfo_to_manifest(xi);
        CHECK(conv.version == "1.0.0" && is_valid_mod_version(conv.version));
    }

    // 5. P1-3: Explicit EndPath -> ScEvSessionEnd::reason ABI mapping.
    {
        CHECK(end_path_to_sdk_reason(0u, false) == kSdkSessionEndLeave);      // EndPath::Leave -> 0
        CHECK(end_path_to_sdk_reason(1u, false) == kSdkSessionEndUnload);     // EndPath::Unload -> 3
        CHECK(end_path_to_sdk_reason(2u, false) == kSdkSessionEndLeave);      // EndPath::Restart -> 0
        CHECK(end_path_to_sdk_reason(3u, false) == kSdkSessionEndDisconnect); // EndPath::Disconnect -> 1
        CHECK(end_path_to_sdk_reason(3u, true) == kSdkSessionEndKicked);      // EndPath::Disconnect (kicked) -> 2
    }

    // 6. P1-4: Duplicate IDs across two manifests block activation and dependents.
    {
        ModManifest a1, a2, dep;
        a1.id = "dup.same"; a1.name = "A1"; a1.version = "1.0.0";
        a2.id = "dup.same"; a2.name = "A2"; a2.version = "1.0.0";
        dep.id = "dup.consumer"; dep.name = "C"; dep.version = "1.0.0";
        dep.dependencies.push_back({"dup.same", "", false});
        auto ord = resolve_load_order({a1, a2, dep});
        CHECK(!ord.ok());
        CHECK(ord.order.empty());
        CHECK(ord.blocked.size() == 2);
        bool saw_dup = false;
        for (const auto& iss : ord.issues)
            if (iss.kind == LoadIssueKind::DuplicateId && iss.mod_id == "dup.same")
                saw_dup = true;
        CHECK(saw_dup);
    }

    // 7. P1-5: Runtime required-dependency activation check & transitive failure propagation.
    {
        ModManifest mod_b, mod_c, mod_opt;
        mod_b.id = "chain.b";
        mod_b.dependencies.push_back({"chain.a", "1.0.0", false});
        mod_c.id = "chain.c";
        mod_c.dependencies.push_back({"chain.b", "1.0.0", false});
        mod_opt.id = "chain.opt";
        mod_opt.dependencies.push_back({"chain.a", "1.0.0", true});

        std::map<std::string, DepActivationState> states;
        states["chain.a"] = DepActivationState::Failed;

        // B fails because required dependency A failed.
        auto rb = check_runtime_dep_activation(mod_b, states);
        CHECK(!rb.ready && !rb.deferred_for_package && rb.failed_dep_id == "chain.a");
        states["chain.b"] = DepActivationState::Failed;

        // C fails transitively because B failed.
        auto rc = check_runtime_dep_activation(mod_c, states);
        CHECK(!rc.ready && !rc.deferred_for_package && rc.failed_dep_id == "chain.b");

        // Optional dependency failure does NOT block mod_opt.
        auto ropt = check_runtime_dep_activation(mod_opt, states);
        CHECK(ropt.ready && !ropt.deferred_for_package);

        // Pending managed package defers dependent DLL cleanly.
        states["chain.a"] = DepActivationState::PendingPackage;
        auto rpend = check_runtime_dep_activation(mod_b, states);
        CHECK(!rpend.ready && rpend.deferred_for_package);

        // Hard failure on another required dep takes precedence over pending package deferral.
        ModManifest mod_mixed;
        mod_mixed.id = "chain.mixed";
        mod_mixed.dependencies.push_back({"chain.a", "", false});
        mod_mixed.dependencies.push_back({"chain.b", "", false});
        auto rmix = check_runtime_dep_activation(mod_mixed, states);
        CHECK(!rmix.ready && !rmix.deferred_for_package && rmix.failed_dep_id == "chain.b");

        // Once package activates, dependent becomes ready.
        states["chain.a"] = DepActivationState::Active;
        auto ract = check_runtime_dep_activation(mod_b, states);
        CHECK(ract.ready && !ract.deferred_for_package);
    }

    // 8. P1-6: Managed package load_after / load_before ordering preserved regardless of discovery order.
    {
        ModManifest pkg_a, pkg_b;
        pkg_a.id = "pkg.alpha"; pkg_a.name = "A"; pkg_a.version = "1.0.0"; pkg_a.kind = ModKind::Package;
        pkg_b.id = "pkg.beta";  pkg_b.name = "B"; pkg_b.version = "1.0.0"; pkg_b.kind = ModKind::Package;
        pkg_b.load_after.push_back("pkg.alpha");
        // Enumerate B before A: resolved order must still place pkg.alpha before pkg.beta.
        auto ord = resolve_load_order({pkg_b, pkg_a});
        CHECK(ord.ok() && ord.order.size() == 2 && ord.order[0] == "pkg.alpha" && ord.order[1] == "pkg.beta");
    }

    // 9. P1-8: Disabled mod ID chunked INI codec handles 45+ long IDs with zero truncation.
    {
        std::set<std::string> disabled;
        for (int i = 0; i < 45; i++) {
            char buf[64];
            snprintf(buf, sizeof buf, "author.long-mod-identifier-num-%04d", i);
            disabled.insert(buf);
        }
        auto chunks = encode_disabled_id_chunks(disabled);
        CHECK(chunks.size() >= 2);
        std::set<std::string> decoded;
        for (const auto& ch : chunks) {
            CHECK(ch.size() < 800u);
            decode_disabled_id_csv(ch, decoded);
        }
        CHECK(decoded == disabled);
        CHECK(encode_disabled_id_chunks({}).empty());

        // Legacy CSV decoding with spaces.
        std::set<std::string> leg;
        decode_disabled_id_csv(" mod.a , mod.b,mod.c ", leg);
        CHECK(leg.size() == 3 && leg.count("mod.a") && leg.count("mod.b") && leg.count("mod.c"));
    }

    // 10. P1-9: UTF-8 code-point boundary-aware truncation (Cyrillic, CJK, emoji, malformed tails).
    {
        // Exact Astra reproduction: 48 Cyrillic 'Я' (2 bytes each = 96 bytes) into char[96].
        std::string cyr;
        for (int i = 0; i < 48; i++)
            cyr += "\xD0\xAF";
        CHECK(cyr.size() == 96u);
        char buf96[96];
        std::memset(buf96, 0x55, sizeof buf96);
        size_t n = copy_utf8_trunc(buf96, sizeof buf96, cyr);
        CHECK(n == 94u && buf96[94] == '\0');
        CHECK(utf8::valid(std::string(buf96, n)));

        // 3-byte CJK '中' (\xE4\xB8\xAD): 10 chars = 30 bytes into char[10] (cap-1=9 -> 9 bytes) and char[9] (cap-1=8 -> 6 bytes).
        std::string cjk;
        for (int i = 0; i < 10; i++)
            cjk += "\xE4\xB8\xAD";
        char buf10[10], buf9[9];
        size_t n10 = copy_utf8_trunc(buf10, sizeof buf10, cjk);
        size_t n9 = copy_utf8_trunc(buf9, sizeof buf9, cjk);
        CHECK(n10 == 9u && utf8::valid(std::string(buf10, n10)));
        CHECK(n9 == 6u && utf8::valid(std::string(buf9, n9)));

        // 4-byte emoji '🌱' (\xF0\x9F\x8C\xB1): 5 emojis = 20 bytes into char[10] (cap-1=9 -> 8 bytes = 2 emojis).
        std::string emo;
        for (int i = 0; i < 5; i++)
            emo += "\xF0\x9F\x8C\xB1";
        size_t ne = copy_utf8_trunc(buf10, sizeof buf10, emo);
        CHECK(ne == 8u && utf8::valid(std::string(buf10, ne)));

        // Orphan lead byte at tail is dropped even when input fits in buffer.
        std::string orphan = std::string("abc") + "\xD0";
        size_t no = copy_utf8_trunc(buf10, sizeof buf10, orphan);
        CHECK(no == 3u && std::string(buf10) == "abc" && utf8::valid(std::string(buf10, no)));
    }

    // 11. P1-16: Metadata-only ModInfo.xml records exposed as ExternalLoader (never Hybrid/ModApiBridge).
    {
        CHECK(effective_query_mod_kind(ModKind::Hybrid, true) == ModKind::ExternalLoader);
        CHECK(effective_query_mod_kind(ModKind::ModApiBridge, true) == ModKind::ExternalLoader);
        CHECK(effective_query_mod_kind(ModKind::Package, true) == ModKind::ExternalLoader);
        CHECK(effective_query_mod_kind(ModKind::Hybrid, false) == ModKind::Hybrid);
        CHECK(effective_query_mod_kind(ModKind::SdkDll, false) == ModKind::SdkDll);
        CHECK(effective_query_mod_kind(ModKind::ModApiBridge, false) == ModKind::ModApiBridge);
    }

    // 12. P1-22: Effective mismatch policy returns host policy on Client, local policy on Host/Solo.
    {
        CHECK(effective_mismatch_policy(true, false, MismatchPolicy::Warn, MismatchPolicy::Strict) ==
              MismatchPolicy::Strict);
        CHECK(effective_mismatch_policy(true, true, MismatchPolicy::Warn, MismatchPolicy::Strict) ==
              MismatchPolicy::Warn);
        CHECK(effective_mismatch_policy(false, false, MismatchPolicy::Warn, MismatchPolicy::Strict) ==
              MismatchPolicy::Warn);
    }

    // 13. P1-27: SemVer 2.0.0 dot-separated prerelease identifier comparison (matches tools/mod_validate.py).
    {
        const std::vector<std::string> ordered = {
            "1.0.0-1",        "1.0.0-2",      "1.0.0-10",      "1.0.0-alpha",
            "1.0.0-alpha.1",  "1.0.0-alpha.beta", "1.0.0-beta", "1.0.0-beta.2",
            "1.0.0-beta.10",  "1.0.0-beta.11", "1.0.0-rc.1",   "1.0.0",
        };
        for (size_t i = 0; i < ordered.size(); i++) {
            SemVer a = parse_semver(ordered[i]);
            CHECK(a.valid);
            CHECK(compare_semver(a, a) == 0);
            for (size_t j = i + 1; j < ordered.size(); j++) {
                SemVer b = parse_semver(ordered[j]);
                CHECK(b.valid);
                CHECK(compare_semver(a, b) < 0);
                CHECK(compare_semver(b, a) > 0);
                CHECK(version_satisfies(ordered[j], ordered[i]));
                CHECK(!version_satisfies(ordered[i], ordered[j]));
            }
        }
        // Huge numeric identifier comparison must not overflow 64-bit integers.
        CHECK(compare_semver(parse_semver("1.0.0-beta.999999999999999999999"),
                             parse_semver("1.0.0-beta.10")) > 0);
        // Dependency resolution uses updated SemVer 2.0.0 prerelease ordering.
        ModManifest dep_a, dep_b;
        dep_a.id = "dep.a"; dep_a.name = "A"; dep_a.version = "1.0.0-beta.10";
        dep_b.id = "dep.b"; dep_b.name = "B"; dep_b.version = "1.0.0";
        dep_b.dependencies.push_back({"dep.a", "1.0.0-beta.2", false});
        auto ord = resolve_load_order({dep_a, dep_b});
        CHECK(ord.ok() && ord.order.size() == 2);
    }

    // 14. REA-B-01: Raw DBPF package wire manifest MUST preserve version "1.0.0" so Strict required_set_hash
    //     stays 100% compatible with 0.8.18 builds (synthetic version suppression happens only in ui_snapshot()).
    {
        wire::mods::ModManifestEntry v100{};
        v100.id = "pkg.test";
        v100.version = "1.0.0";
        v100.kind = static_cast<uint8_t>(ModKind::Package);
        v100.tier = static_cast<uint8_t>(ModTier::GameplaySync);
        v100.content_hash64 = 1ull;

        wire::mods::ModManifestEntry vempty = v100;
        vempty.version.clear();

        const uint64_t d_v100 = compute_required_set_hash({v100});
        const uint64_t d_empty = compute_required_set_hash({vempty});
        CHECK(d_v100 == 0xf0c5340c4cd2770full);
        CHECK(d_v100 != d_empty);
        const ModMatchReport strict_same = compute_mod_diff({v100}, {v100}, MismatchPolicy::Strict);
        CHECK(strict_same.allow_join && strict_same.mismatch_count == 0u);
        const ModMatchReport strict_diff = compute_mod_diff({v100}, {vempty}, MismatchPolicy::Strict);
        CHECK(!strict_diff.allow_join);
    }
}

int main()
{
    test_cap_mods_handshake();
    test_wire_mods_codecs_and_fuzz();
    test_mod_blob_wire_and_assembler();
    test_paginated_manifest_and_limiter();
    test_sync_v11_payloads_and_stores();
    test_mod_json_and_modinfo_xml();
    test_load_order_and_conflicts();
    test_classifier_and_dbpf_hashing();
    test_mod_diff_and_clipboard();
    test_rate_limiter_and_store_feature();
    test_p0_p1_hardening_and_bem_strip();
    test_wave6c_audit_fixes();
    printf("modsdk_core_tests: %s\n", g_fail ? "FAIL" : "OK");
    return g_fail ? 1 : 0;
}
