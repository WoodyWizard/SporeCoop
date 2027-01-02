// Phase 0 Golden Wire Equivalence Tests (standalone single-TU C++20 unit test).
// Pins exact wire byte sequences for EVERY header in mods/coop/wire/*.h, city v1/v2 blobs in
// mods/coop/space_allies.h, lobby codecs in mods/coop/net/lobby.h, session report messages in
// mods/coop/net/sreport.h, field replication batches in mods/coop/fields_wire.h, and core
// header-only protocol payloads in mods/coop/net/protocol.h.
//
// Build and run:
//   g++ -std=c++20 -O1 -g -Wall -Werror -fsanitize=address,undefined -Imods/coop -o /tmp/wire_golden_tests tests/wire_golden_tests.cpp && /tmp/wire_golden_tests

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "fields_wire.h"
#include "net/lobby.h"
#include "net/protocol.h"
#include "net/sreport.h"
#include "net/wire/mods.h"
#include "space_allies.h"
#include "wire/adv_editor.h"
#include "wire/adventure.h"
#include "wire/cell.h"
#include "wire/civ.h"
#include "wire/common.h"
#include "wire/creature_social.h"
#include "wire/dna.h"
#include "wire/history.h"
#include "wire/rivals.h"
#include "wire/rivals_faction.h"
#include "wire/shared_res.h"
#include "wire/space_allies.h"
#include "wire/space_badges.h"
#include "wire/space_contracts.h"
#include "wire/space_core.h"
#include "wire/space_diplomacy.h"
#include "wire/space_eco.h"
#include "wire/space_finale.h"
#include "wire/space_map.h"
#include "wire/space_planets.h"
#include "wire/space_rivalry.h"
#include "wire/space_trade.h"
#include "wire/space_ufo.h"
#include "wire/tribe_anim.h"
#include "wire/tribe_cmd.h"
#define WSYNC_PORTABLE_ONLY
#include "wsync.h"
#undef WSYNC_PORTABLE_ONLY
#define VOTE_WIRE_ONLY
#include "vote.cpp"
#undef VOTE_WIRE_ONLY

namespace {

int g_fail = 0;
int g_checks = 0;
int g_golden = 0;

#define CHECK(c, ...)                                                    \
    do {                                                                 \
        g_checks++;                                                      \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s ", __FILE__, __LINE__, #c);         \
            printf(__VA_ARGS__);                                         \
            printf("\n");                                                \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

std::string to_hex(const std::vector<uint8_t>& v)
{
    static const char* kHex = "0123456789abcdef";
    std::string s;
    s.reserve(v.size() * 2);
    for (uint8_t b : v) {
        s.push_back(kHex[b >> 4]);
        s.push_back(kHex[b & 0x0F]);
    }
    return s;
}

std::string strip_spaces(const char* s)
{
    std::string out;
    for (const char* p = s; *p; p++)
        if (*p != ' ' && *p != '\n' && *p != '\t')
            out.push_back(*p);
    return out;
}

#define CHECK_GOLDEN_HEX(name, got_bytes, want_hex)                                                    \
    do {                                                                                               \
        const std::string _want = strip_spaces(want_hex);                                              \
        const std::string _got = to_hex(got_bytes);                                                    \
        CHECK(_got == _want, "%s: got %s (%zu B), want %s (%zu B)", (name), _got.c_str(),              \
              (got_bytes).size(), _want.c_str(), _want.size() / 2);                                    \
        g_golden++;                                                                                    \
    } while (0)

template <class T>
std::vector<uint8_t> enc(const T& x)
{
    net::Writer w;
    x.write(w);
    return w.data;
}

template <class T>
void rejects(const char* name, const std::vector<uint8_t>& b)
{
    net::Reader r(b.data(), b.size());
    T y{};
    CHECK(!y.read(r), "%s: unexpectedly accepted %zu bytes (%s)", name, b.size(), to_hex(b).c_str());
}

// Verify golden hex, clean round-trip with r.left() == 0, re-encode equivalence,
// and rejection of EVERY truncated prefix [0 .. size-1].
template <class T>
void golden_strict(const char* name, const T& x, const char* want_hex)
{
    auto b = enc(x);
    CHECK_GOLDEN_HEX(name, b, want_hex);

    net::Reader r(b.data(), b.size());
    T y{};
    CHECK(y.read(r), "%s: golden bytes rejected by read()", name);
    CHECK(r.left() == 0, "%s: %zu trailing bytes left after read()", name, r.left());
    auto re = enc(y);
    CHECK(re == b, "%s: re-encoded bytes differ (%s vs %s)", name, to_hex(re).c_str(), to_hex(b).c_str());

    // Every strictly shorter prefix must be cleanly rejected with zero UB/ASan issues.
    for (size_t len = 0; len < b.size(); len++) {
        net::Reader tr(b.data(), len);
        T z{};
        CHECK(!z.read(tr), "%s: truncated prefix %zu/%zu accepted", name, len, b.size());
    }
}

// Variant for structs with optional trailing fields: verifies golden hex, exact round-trip,
// re-encode equivalence, rejection of all prefixes < min_mandatory, and UB/ASan-clean parsing
// across all prefixes [0 .. size-1].
template <class T>
void golden_opt(const char* name, const T& x, const char* want_hex, size_t min_mandatory)
{
    auto b = enc(x);
    CHECK_GOLDEN_HEX(name, b, want_hex);

    net::Reader r(b.data(), b.size());
    T y{};
    CHECK(y.read(r), "%s: golden bytes rejected by read()", name);
    CHECK(r.left() == 0, "%s: %zu trailing bytes left after read()", name, r.left());
    auto re = enc(y);
    CHECK(re == b, "%s: re-encoded bytes differ (%s vs %s)", name, to_hex(re).c_str(), to_hex(b).c_str());

    for (size_t len = 0; len < b.size(); len++) {
        net::Reader tr(b.data(), len);
        T z{};
        bool ok = z.read(tr);
        if (len < min_mandatory)
            CHECK(!ok, "%s: truncated mandatory prefix %zu/%zu accepted", name, len, min_mandatory);
    }
}

// ---------------------------------------------------------------- wire/common.h
void test_wire_common()
{
    wire::Key3 k{{0x11223344u, 0x55667788u, 0x99AABBCCu}};
    net::Writer wk;
    wire::put_key(wk, k);
    CHECK_GOLDEN_HEX("common::Key3", wk.data, "44332211 88776655 ccbbaa99");
    {
        net::Reader r(wk.data.data(), wk.data.size());
        wire::Key3 k2 = wire::get_key(r);
        CHECK(r.ok() && r.left() == 0 && k2 == k, "common::Key3 round-trip");
        net::Reader rt(wk.data.data(), wk.data.size() - 1);
        (void)wire::get_key(rt);
        CHECK(!rt.ok(), "common::Key3 truncated rejected");
    }

    std::vector<uint32_t> vals = {0x01020304u, 0xDEADBEEFu, 0xCAFEBABEu};
    net::Writer wu;
    wire::put_u32s8(wu, vals);
    CHECK_GOLDEN_HEX("common::u32s8", wu.data, "03 04030201 efbeadde bebafeca");
    {
        net::Reader r(wu.data.data(), wu.data.size());
        std::vector<uint32_t> out;
        CHECK(wire::get_u32s8(r, out) && r.left() == 0 && out == vals, "common::u32s8 round-trip");
        for (size_t len = 0; len < wu.data.size(); len++) {
            net::Reader tr(wu.data.data(), len);
            std::vector<uint32_t> bad;
            CHECK(!wire::get_u32s8(tr, bad) && bad.empty(), "common::u32s8 cut %zu rejected", len);
        }
    }
    // Max-truncation check on put_u32s8
    net::Writer wcap;
    wire::put_u32s8(wcap, vals, 2);
    CHECK(wcap.data.size() == 1 + 2 * 4 && wcap.data[0] == 2, "common::u32s8 capped at 2");
}

// ---------------------------------------------------------------- wire/adv_editor.h
void test_wire_adv_editor()
{
    namespace ae = wire::adv_editor;
    const ae::DraftHeader hdr{{{0x01020304u, 0x05060708u, 0x090A0B0Cu}}, 0x13572468u};
    const wire::Key3 cap_key{{0xAA112233u, 0xBB445566u, 0xCC778899u}};
    const wire::Key3 prop_key{{0x10203040u, 0x50607080u, 0x90A0B0C0u}};

    golden_strict("adv_editor::DraftHeader", hdr, "04030201 08070605 0c0b0a09 68245713");

    ae::MarkerRec m1;
    m1.uid = 101;
    m1.class_id = -1; // boundary signed -1
    m1.class_key = prop_key;
    m1.act = 3;
    m1.pos[0] = -12.5f; m1.pos[1] = 3.75f; m1.pos[2] = 1024.5f;
    m1.rot[0] = 0.5f; m1.rot[1] = -0.5f; m1.rot[2] = 0.5f; m1.rot[3] = 0.5f;
    m1.scale = 1.5f;
    golden_strict("adv_editor::MarkerRec", m1,
                  "65000000 ffffffff 40302010 80706050 c0b0a090 03 "
                  "000048c1 00007040 00108044 0000003f 000000bf 0000003f 0000003f 0000c03f");
    {
        ae::MarkerRec bad = m1;
        bad.uid = 0;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec uid=0", enc(bad));
        bad = m1; bad.class_id = -2;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec class_id=-2", enc(bad));
        bad = m1; bad.act = ae::kMaxActs;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec act>=8", enc(bad));
        bad = m1; bad.pos[0] = ae::kMaxCoord + 1.f;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec pos out of range", enc(bad));
        bad = m1; bad.rot[0] = 0; bad.rot[1] = 0; bad.rot[2] = 0; bad.rot[3] = 0;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec zero quat", enc(bad));
        bad = m1; bad.scale = -0.5f;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec neg scale", enc(bad));
        bad = m1; bad.scale = NAN;
        rejects<ae::MarkerRec>("adv_editor::MarkerRec NaN scale", enc(bad));
    }

    // All 8 OpData variants
    {
        ae::OpData op;
        op.kind = ae::OP_CREATE_MARKER;
        op.uid = 202; op.class_id = 17; op.key = prop_key; op.act = 2;
        op.pos[0] = 0.25f; op.pos[1] = -0.75f; op.pos[2] = 42.25f;
        op.rot[0] = 0.f; op.rot[1] = 0.f; op.rot[2] = 0.f; op.rot[3] = 1.f;
        op.scale = 2.5f;
        golden_strict("adv_editor::OpData(CREATE)", op,
                      "01 ca000000 11000000 40302010 80706050 c0b0a090 02 "
                      "0000803e 000040bf 00002942 00000000 00000000 00000000 0000803f 00002040");
    }
    {
        ae::OpData op;
        op.kind = ae::OP_DELETE_MARKER;
        op.uid = 202;
        golden_strict("adv_editor::OpData(DELETE)", op, "02 ca000000");
        op.uid = 0;
        rejects<ae::OpData>("adv_editor::OpData(DELETE) uid=0", enc(op));
    }
    {
        ae::OpData op;
        op.kind = ae::OP_TRANSFORM_MARKER;
        op.uid = 203;
        op.pos[0] = -125.5f; op.pos[1] = 0.5f; op.pos[2] = 300.75f;
        op.rot[0] = -0.5f; op.rot[1] = 0.5f; op.rot[2] = -0.5f; op.rot[3] = 0.5f;
        op.scale = 0.0f; // boundary valid_scale == 0.f
        golden_strict("adv_editor::OpData(TRANSFORM)", op,
                      "03 cb000000 0000fbc2 0000003f 00609643 000000bf 0000003f 000000bf 0000003f 00000000");
    }
    {
        ae::OpData op; op.kind = ae::OP_ADD_ACT; op.act = 4;
        golden_strict("adv_editor::OpData(ADD_ACT)", op, "04 04");
    }
    {
        ae::OpData op; op.kind = ae::OP_DELETE_ACT; op.act = 7;
        golden_strict("adv_editor::OpData(DELETE_ACT)", op, "05 07");
        op.act = 8;
        rejects<ae::OpData>("adv_editor::OpData(DELETE_ACT) act=8", enc(op));
    }
    {
        ae::OpData op; op.kind = ae::OP_SET_CAPTAIN; op.key = cap_key;
        golden_strict("adv_editor::OpData(SET_CAPTAIN)", op, "06 332211aa 665544bb 998877cc");
    }
    {
        ae::OpData op; op.kind = ae::OP_UNDO;
        golden_strict("adv_editor::OpData(UNDO)", op, "07");
    }
    {
        ae::OpData op; op.kind = ae::OP_REDO;
        golden_strict("adv_editor::OpData(REDO)", op, "08");
        rejects<ae::OpData>("adv_editor::OpData unknown kind 9", {9});
    }

    // K_HELLO_SYNC
    ae::HelloSync hs{hdr, 0x0000012Cu};
    golden_strict("adv_editor::HelloSync", hs, "04030201 08070605 0c0b0a09 68245713 2c010000");

    // K_SNAPSHOT with 2 markers
    ae::MarkerRec m2 = m1;
    m2.uid = 102; m2.class_id = 7; m2.act = 0; m2.pos[0] = 0.5f; m2.pos[1] = -2.0f; m2.pos[2] = 1.5f; m2.scale = 0.5f;
    ae::SnapshotChunk snap;
    snap.hdr = hdr;
    snap.rev = 55;
    snap.num_acts = 4;
    snap.current_act = 2;
    snap.captain_key = cap_key;
    snap.chunk_idx = 0;
    snap.chunk_total = 3;
    snap.markers = {m1, m2};
    golden_strict("adv_editor::SnapshotChunk", snap,
                  "04030201 08070605 0c0b0a09 68245713 37000000 04 02 332211aa 665544bb 998877cc 00 03 02 "
                  "65000000 ffffffff 40302010 80706050 c0b0a090 03 000048c1 00007040 00108044 0000003f 000000bf 0000003f 0000003f 0000c03f "
                  "66000000 07000000 40302010 80706050 c0b0a090 00 0000003f 000000c0 0000c03f 0000003f 000000bf 0000003f 0000003f 0000003f");
    {
        ae::SnapshotChunk bad = snap;
        bad.hdr.session_id = 0;
        rejects<ae::SnapshotChunk>("adv_editor::SnapshotChunk session_id=0", enc(bad));
        bad = snap; bad.current_act = bad.num_acts;
        rejects<ae::SnapshotChunk>("adv_editor::SnapshotChunk current_act>=num_acts", enc(bad));
        bad = snap; bad.chunk_idx = bad.chunk_total;
        rejects<ae::SnapshotChunk>("adv_editor::SnapshotChunk chunk_idx>=total", enc(bad));
    }

    // K_OP_REQ
    ae::OpReq req;
    req.hdr = hdr;
    req.client_op_id = 0x00AB00CDu;
    req.op.kind = ae::OP_CREATE_MARKER;
    req.op.uid = 0; // guest request before host assigns uid
    req.op.class_id = -1;
    req.op.key = prop_key;
    req.op.act = 1;
    req.op.pos[0] = 1.5f; req.op.pos[1] = -2.5f; req.op.pos[2] = 3.75f;
    req.op.rot[3] = 1.f;
    req.op.scale = 1.25f;
    golden_strict("adv_editor::OpReq", req,
                  "04030201 08070605 0c0b0a09 68245713 cd00ab00 "
                  "01 00000000 ffffffff 40302010 80706050 c0b0a090 01 "
                  "0000c03f 000020c0 00007040 00000000 00000000 00000000 0000803f 0000a03f");

    // K_OP_APPLIED
    ae::OpApplied app;
    app.hdr = hdr;
    app.rev = 56;
    app.actor_id = 2;
    app.client_op_id = 0x00AB00CDu;
    app.flags = ae::kAppliedFlagFromUndo;
    app.actor_undo_depth = 4;
    app.actor_redo_depth = 1;
    app.op = req.op;
    app.op.uid = 303;
    golden_strict("adv_editor::OpApplied", app,
                  "04030201 08070605 0c0b0a09 68245713 38000000 02 cd00ab00 01 04 01 "
                  "01 2f010000 ffffffff 40302010 80706050 c0b0a090 01 "
                  "0000c03f 000020c0 00007040 00000000 00000000 00000000 0000803f 0000a03f");
    {
        ae::OpApplied bad = app;
        bad.rev = 0;
        rejects<ae::OpApplied>("adv_editor::OpApplied rev=0", enc(bad));
        bad = app; bad.flags = 0x04;
        rejects<ae::OpApplied>("adv_editor::OpApplied invalid flag", enc(bad));
        bad = app; bad.op.uid = 0;
        rejects<ae::OpApplied>("adv_editor::OpApplied CREATE uid=0", enc(bad));
        bad = app; bad.op = {}; bad.op.kind = ae::OP_UNDO;
        rejects<ae::OpApplied>("adv_editor::OpApplied raw UNDO", enc(bad));
    }

    // K_LEASE
    ae::LeaseMsg lease{hdr, ae::LEASE_GRANT, 303u, 2u, 15000u};
    golden_strict("adv_editor::LeaseMsg", lease, "04030201 08070605 0c0b0a09 68245713 04 2f010000 02 983a0000");
    {
        ae::LeaseMsg bad = lease;
        bad.action = 0;
        rejects<ae::LeaseMsg>("adv_editor::LeaseMsg action=0", enc(bad));
        bad = lease; bad.ttl_ms = ae::kMaxLeaseTtlMs + 1;
        rejects<ae::LeaseMsg>("adv_editor::LeaseMsg ttl>max", enc(bad));
    }

    // K_DRAG_PREVIEW
    ae::DragPreview drag;
    drag.hdr = hdr;
    drag.actor_id = 1;
    drag.uid = 303;
    drag.pos[0] = -0.5f; drag.pos[1] = 13.375f; drag.pos[2] = -42.25f;
    drag.rot[0] = 0.5f; drag.rot[1] = 0.5f; drag.rot[2] = -0.5f; drag.rot[3] = 0.5f;
    drag.scale = 0.75f;
    golden_strict("adv_editor::DragPreview", drag,
                  "04030201 08070605 0c0b0a09 68245713 01 2f010000 "
                  "000000bf 00005641 000029c2 0000003f 0000003f 000000bf 0000003f 0000403f");

    // K_OP_REJECT
    ae::OpReject rej{hdr, 0x00AB00CDu, ae::REJECT_LEASE_HELD, 1u, 303u};
    golden_strict("adv_editor::OpReject", rej, "04030201 08070605 0c0b0a09 68245713 cd00ab00 01 01 2f010000");
    {
        ae::OpReject bad = rej;
        bad.reason = ae::REJECT_NONE;
        rejects<ae::OpReject>("adv_editor::OpReject reason=0", enc(bad));
    }
}

// ---------------------------------------------------------------- wire/adventure.h
void test_wire_adventure()
{
    namespace adv = wire::adventure;
    const adv::RunHeader hdr{{{0x11112222u, 0x33334444u, 0x55556666u}}, 0x00C0FFEEu};
    const adv::GoalData goal{2u, 5u, 3u, 0x10203040u, 0x50607080u, 10u, 0xABCDEF01u, 4u};

    golden_strict("adventure::RunHeader", hdr, "22221111 44443333 66665555 eeffc000");
    golden_strict("adventure::GoalData", goal,
                  "02000000 05000000 03000000 40302010 80706050 0a000000 01efcdab 04000000");
    {
        adv::GoalData bad = goal;
        bad.act = adv::kMaxAct + 1;
        rejects<adv::GoalData>("adventure::GoalData act>max", enc(bad));
        bad = goal; bad.slot = adv::kMaxGoalSlot + 1;
        rejects<adv::GoalData>("adventure::GoalData slot>max", enc(bad));
        bad = goal; bad.count = adv::kMaxGoalCount + 1;
        rejects<adv::GoalData>("adventure::GoalData count>max", enc(bad));
    }

    golden_strict("adventure::Hello", adv::Hello{hdr, 0x00001001u, 42u},
                  "22221111 44443333 66665555 eeffc000 01100000 2a000000");
    golden_strict("adventure::Welcome", adv::Welcome{hdr, 0x00001001u, 2u, 3u, 45u},
                  "22221111 44443333 66665555 eeffc000 01100000 02000000 03000000 2d000000");
    {
        adv::Welcome bad{hdr, 1u, 2u, 11u, 45u};
        rejects<adv::Welcome>("adventure::Welcome state>10", enc(bad));
    }
    golden_strict("adventure::Propose", adv::Propose{hdr, goal},
                  "22221111 44443333 66665555 eeffc000 "
                  "02000000 05000000 03000000 40302010 80706050 0a000000 01efcdab 04000000");
    golden_strict("adventure::Commit", adv::Commit{hdr, 46u, goal},
                  "22221111 44443333 66665555 eeffc000 2e000000 "
                  "02000000 05000000 03000000 40302010 80706050 0a000000 01efcdab 04000000");
    {
        adv::Commit bad{hdr, 0u, goal};
        rejects<adv::Commit>("adventure::Commit seq=0", enc(bad));
    }
    golden_strict("adventure::ActChange", adv::ActChange{hdr, 47u, 3u},
                  "22221111 44443333 66665555 eeffc000 2f000000 03000000");
    golden_strict("adventure::Outcome(win)", adv::Outcome{hdr, 48u, 5u},
                  "22221111 44443333 66665555 eeffc000 30000000 05");
    golden_strict("adventure::Outcome(loss)", adv::Outcome{hdr, 49u, 6u},
                  "22221111 44443333 66665555 eeffc000 31000000 06");
    {
        adv::Outcome bad{hdr, 48u, 4u};
        rejects<adv::Outcome>("adventure::Outcome state=4", enc(bad));
    }
    golden_strict("adventure::Death", adv::Death{hdr, 50u, 0x99887766u, 3u},
                  "22221111 44443333 66665555 eeffc000 32000000 66778899 03");
    {
        adv::Death bad{hdr, 50u, 0x99887766u, 0u};
        rejects<adv::Death>("adventure::Death deaths=0", enc(bad));
    }
    golden_strict("adventure::Hit", adv::Hit{hdr, 0xDEAD1234u, 7, 0x00000055u, 42.25f, -3},
                  "22221111 44443333 66665555 eeffc000 3412adde 07000000 55000000 00002942 fdffffff");
    {
        adv::Hit bad{hdr, 1u, -1, 1u, 10.f, 0};
        rejects<adv::Hit>("adventure::Hit class_id=-1", enc(bad));
        bad = adv::Hit{hdr, 1u, 0, 1u, 0.f, 0};
        rejects<adv::Hit>("adventure::Hit damage=0", enc(bad));
        bad = adv::Hit{hdr, 1u, 0, 1u, NAN, 0};
        rejects<adv::Hit>("adventure::Hit damage=NaN", enc(bad));
    }

    adv::ActorBatch ab;
    ab.hdr = hdr;
    ab.time_ms = 0x00123456u;
    adv::ActorSample s1;
    s1.host_key = 0x00010001u; s1.marker_hash = 0xAABB0011u; s1.class_id = 3;
    s1.pos[0] = -12.5f; s1.pos[1] = 0.25f; s1.pos[2] = 42.25f;
    s1.rot[0] = 0.5f; s1.rot[1] = -0.5f; s1.rot[2] = 0.5f; s1.rot[3] = 0.5f;
    s1.vel[0] = -1.5f; s1.vel[1] = 2.0f; s1.vel[2] = -0.5f;
    s1.hp = 75.5f; s1.max_hp = 100.0f;
    s1.flags = adv::kActorFlagHoldingItem;
    adv::ActorSample s2 = s1;
    s2.host_key = 0x00010002u; s2.class_id = 0; s2.hp = 0.0f;
    s2.flags = adv::kActorFlagDead | adv::kActorFlagHoldingItem;
    ab.actors = {s1, s2};
    golden_strict("adventure::ActorBatch", ab,
                  "22221111 44443333 66665555 eeffc000 56341200 02 "
                  "01000100 1100bbaa 03000000 000048c1 0000803e 00002942 0000003f 000000bf 0000003f 0000003f "
                  "0000c0bf 00000040 000000bf 00009742 0000c842 02 "
                  "02000100 1100bbaa 00000000 000048c1 0000803e 00002942 0000003f 000000bf 0000003f 0000003f "
                  "0000c0bf 00000040 000000bf 00000000 0000c842 03");
    {
        adv::ActorBatch bad = ab;
        bad.actors[0].flags = 0x04;
        rejects<adv::ActorBatch>("adventure::ActorBatch invalid flag", enc(bad));
        bad = ab; bad.actors[0].hp = -1.f;
        rejects<adv::ActorBatch>("adventure::ActorBatch neg hp", enc(bad));
        bad = ab; bad.actors[0].vel[1] = INFINITY;
        rejects<adv::ActorBatch>("adventure::ActorBatch Inf vel", enc(bad));
    }

    // HostAdventure with multi-byte UTF-8 title ("Star <U+2605> <Cyrillic Put>")
    adv::HostAdventure ha;
    ha.active = 1;
    ha.raw_key = {{0x01010101u, 0x366A930Du, 0x40626200u}};
    ha.mission = hdr.mission;
    ha.title = "Star \xE2\x98\x85 \xD0\x9F\xD1\x83\xD1\x82\xD1\x8C";
    golden_strict("adventure::HostAdventure", ha,
                  "01 01010101 0d936a36 00626240 22221111 44443333 66665555 "
                  "11 5374617220e2988520d09fd183d182d18c");
    {
        auto bad = enc(ha);
        bad[0] = 2;
        rejects<adv::HostAdventure>("adventure::HostAdventure active=2", bad);
    }

    adv::ActorAnimBatch aab;
    aab.hdr = hdr;
    aab.anims = {
        {0x00010001u, 0x04C6CB02u, 0u, 1u, -7},
        {0x00010002u, 0x05A5B7A1u, 2u, 0u, 128},
    };
    golden_strict("adventure::ActorAnimBatch", aab,
                  "22221111 44443333 66665555 eeffc000 02 "
                  "01000100 02cbc604 00 01 f9ffffff "
                  "02000100 a1b7a505 02 00 80000000");
    {
        adv::ActorAnimBatch bad = aab;
        bad.anims[0].how = 3;
        rejects<adv::ActorAnimBatch>("adventure::ActorAnimBatch how=3", enc(bad));
        bad = aab; bad.anims[0].anim = 0;
        rejects<adv::ActorAnimBatch>("adventure::ActorAnimBatch anim=0", enc(bad));
    }
}

// ---------------------------------------------------------------- wire/history.h
void test_wire_history()
{
    namespace h = wire::history;
    h::Record rec;
    rec.flags = h::kFlagOwn;
    rec.cards[0] = 0x04A3B001u;
    rec.cards[1] = 0x04A3B002u;
    rec.cards[2] = 0x04A3B003u;
    rec.cards[3] = 0x04A3B004u;
    rec.cards[4] = 0x00000000u;
    rec.social = -0.75f;
    rec.combat = 13.375f;
    golden_strict("history::Record", rec,
                  "01 01b0a304 02b0a304 03b0a304 04b0a304 00000000 000040bf 00005641");
    {
        h::Record bad = rec;
        bad.social = NAN;
        rejects<h::Record>("history::Record NaN social", enc(bad));
        bad = rec; bad.combat = INFINITY;
        rejects<h::Record>("history::Record Inf combat", enc(bad));
    }

    golden_strict("history::Cell", h::Cell{0x04A3B001u}, "01b0a304");
    golden_strict("history::Pick", h::Pick{{0x11110001u, 0x22220002u, 0x33330003u, 0x44440004u}},
                  "01001111 02002222 03003333 04004444");
}

// ---------------------------------------------------------------- wire/rivals.h
void test_wire_rivals()
{
    namespace rv = wire::rivals;
    rv::Snapshot sn;
    sn.version = rv::kWireVersion;
    sn.rev = 0x00001A2Bu;
    sn.stage_modes[0] = 0; sn.stage_modes[1] = 1; sn.stage_modes[2] = 1; sn.stage_modes[3] = 0; sn.stage_modes[4] = 1;
    sn.catchup_secs = 240;
    sn.draft_picks = 3;
    sn.base_distance = (uint8_t)::rivals::BaseDistance::Far;

    sn.rel_pairs[0] = 0; sn.rel_pairs[1] = 1; sn.rel_pairs[2] = 2;
    sn.rel_pairs[3] = 1; sn.rel_pairs[4] = 0; sn.rel_pairs[5] = 2;
    sn.proposals = {{0, 1, 1}, {2, 3, 2}};
    sn.breaks = {{0, 2, 2, 455}};

    sn.inf_balance[0] = 120; sn.inf_balance[1] = -15; sn.inf_balance[2] = 0; sn.inf_balance[3] = 350;
    sn.inf_buys[0] = 2; sn.inf_buys[1] = 0; sn.inf_buys[2] = 5; sn.inf_buys[3] = 1;
    sn.protections = {{1, 0x0A0B0C0Du, 5995}, {3, 0x11223344u, 1200}};

    sn.race_stage = (uint8_t)::rivals::Stage::Tribe;
    sn.race_winner = 1;
    sn.race_finished = 2;
    sn.race_flags = 3;
    sn.catchup_remaining_tenths = 1234;
    sn.progress[0] = {1, 2, 75.5f, 12.25f, 4, 2, -0.5f};
    sn.progress[1] = {1, 1, 100.0f, 30.0f, 5, 1, 1.5f};
    sn.progress[2] = {1, 0, 42.25f, -1.5f, 2, 3, 0.25f};
    sn.progress[3] = {0, 0, 0.0f, 0.0f, 0, 0, 0.0f};

    sn.draft_active = 1;
    sn.draft_stage = (uint8_t)::rivals::Stage::Tribe;
    sn.draft_winner = 1;
    sn.draft_total_picks = 6;
    sn.draft_winner_payout = 250;
    sn.draft_remaining_tenths = 450;
    sn.draft_items = {
        {0xAA11BB22u, 1, "Spear \xE2\x98\x85"},
        {0xCC33DD44u, 2, "\xD0\x9C\xD0\xB5\xD1\x87"},
    };
    sn.draft_players[0] = {1, 0, {0xAA11BB22u}};
    sn.draft_players[1] = {0, 1, {0xAA11BB22u, 0xCC33DD44u}};
    sn.draft_players[2] = {3, 0, {}};
    sn.draft_players[3] = {0, 1, {}};
    sn.pending_payout[0] = 0; sn.pending_payout[1] = 250; sn.pending_payout[2] = -10; sn.pending_payout[3] = 50;

    sn.chronicle_totals[0] = 140; sn.chronicle_totals[1] = 225; sn.chronicle_totals[2] = -20; sn.chronicle_totals[3] = 95;
    sn.chronicle_history = {
        {0, 1, 100, "Stage win"},
        {2, 2, -15, "\xD0\xA8\xD1\x82\xD1\x80\xD0\xB0\xD1\x84"},
    };
    golden_strict("rivals::Snapshot", sn,
                  "01 2b1a0000 0001010001 f000 03 02 "
                  "000102010002 02 000101 020302 01 000202c701 "
                  "78000000 0200 f1ffffff 0000 00000000 0500 5e010000 0100 "
                  "02 01 0d0c0b0a 6b17 03 44332211 b004 "
                  "02 01 02 03 d204 "
                  "01 02 00009742 00004441 0400 0200 000000bf "
                  "01 01 0000c842 0000f041 0500 0100 0000c03f "
                  "01 00 00002942 0000c0bf 0200 0300 0000803e "
                  "00 00 00000000 00000000 0000 0000 00000000 "
                  "01 02 01 0600 fa000000 c201 "
                  "02 22bb11aa 01 09537065617220e29885 44dd33cc 02 06d09cd0b5d187 "
                  "01 00 01 22bb11aa 00000000 "
                  "00 01 02 22bb11aa 44dd33cc fa000000 "
                  "03 00 00 f6ffffff "
                  "00 01 00 32000000 "
                  "8c000000 e1000000 ecffffff 5f000000 "
                  "02 00 01 64000000 0953746167652077696e 02 02 f1ffffff 0ad0a8d182d180d0b0d184");
    {
        auto bad = enc(sn);
        bad[0] = 2; // bad wire version
        rejects<rv::Snapshot>("rivals::Snapshot bad version", bad);
        rv::Snapshot s2 = sn;
        s2.catchup_secs = 10; // below kMinCatchupSecs (60)
        rejects<rv::Snapshot>("rivals::Snapshot catchup_secs<60", enc(s2));
        s2 = sn; s2.proposals[0].from = s2.proposals[0].to;
        rejects<rv::Snapshot>("rivals::Snapshot self-proposal", enc(s2));
        s2 = sn; s2.progress[0].primary = NAN;
        rejects<rv::Snapshot>("rivals::Snapshot NaN progress", enc(s2));
    }
    // Optional BUG-2197 Chronicle tie-break trailer appended after unchanged v1 prefix.
    {
        const size_t v1_len = enc(sn).size();
        rv::Snapshot sn_tb = sn;
        sn_tb.has_chronicle_tiebreak = true;
        sn_tb.chronicle_stage_wins[0] = 2;
        sn_tb.chronicle_stage_wins[1] = 1;
        sn_tb.chronicle_stage_wins[2] = 0;
        sn_tb.chronicle_stage_wins[3] = 3;
        sn_tb.chronicle_core_mask = 0x05u;
        golden_opt("rivals::Snapshot(tiebreak)", sn_tb,
                   "01 2b1a0000 0001010001 f000 03 02 "
                   "000102010002 02 000101 020302 01 000202c701 "
                   "78000000 0200 f1ffffff 0000 00000000 0500 5e010000 0100 "
                   "02 01 0d0c0b0a 6b17 03 44332211 b004 "
                   "02 01 02 03 d204 "
                   "01 02 00009742 00004441 0400 0200 000000bf "
                   "01 01 0000c842 0000f041 0500 0100 0000c03f "
                   "01 00 00002942 0000c0bf 0200 0300 0000803e "
                   "00 00 00000000 00000000 0000 0000 00000000 "
                   "01 02 01 0600 fa000000 c201 "
                   "02 22bb11aa 01 09537065617220e29885 44dd33cc 02 06d09cd0b5d187 "
                   "01 00 01 22bb11aa 00000000 "
                   "00 01 02 22bb11aa 44dd33cc fa000000 "
                   "03 00 00 f6ffffff "
                   "00 01 00 32000000 "
                   "8c000000 e1000000 ecffffff 5f000000 "
                   "02 00 01 64000000 0953746167652077696e 02 02 f1ffffff 0ad0a8d182d180d0b0d184 "
                   "5652 01 01 0200 0100 0000 0300 05",
                   v1_len);
        auto b = enc(sn_tb);
        auto bad_m = b; bad_m[v1_len] = 0;
        rejects<rv::Snapshot>("rivals::Snapshot bad trailer magic", bad_m);
        auto bad_c = b; bad_c.back() = 0x10u;
        rejects<rv::Snapshot>("rivals::Snapshot bad core_mask", bad_c);
        auto trunc_t = b; trunc_t.pop_back();
        rejects<rv::Snapshot>("rivals::Snapshot truncated trailer", trunc_t);

        // Optional BUG-2197 + BUG-2198 combined trailer (flags = 0x03: tiebreak + pending_payout_stage).
        rv::Snapshot sn_both = sn_tb;
        sn_both.has_pending_payout_stage = true;
        sn_both.pending_payout_stage[0] = 255;
        sn_both.pending_payout_stage[1] = (uint8_t)::rivals::Stage::Tribe;
        sn_both.pending_payout_stage[2] = 255;
        sn_both.pending_payout_stage[3] = (uint8_t)::rivals::Stage::Civ;
        golden_opt("rivals::Snapshot(tiebreak+payout_stage)", sn_both,
                   "01 2b1a0000 0001010001 f000 03 02 "
                   "000102010002 02 000101 020302 01 000202c701 "
                   "78000000 0200 f1ffffff 0000 00000000 0500 5e010000 0100 "
                   "02 01 0d0c0b0a 6b17 03 44332211 b004 "
                   "02 01 02 03 d204 "
                   "01 02 00009742 00004441 0400 0200 000000bf "
                   "01 01 0000c842 0000f041 0500 0100 0000c03f "
                   "01 00 00002942 0000c0bf 0200 0300 0000803e "
                   "00 00 00000000 00000000 0000 0000 00000000 "
                   "01 02 01 0600 fa000000 c201 "
                   "02 22bb11aa 01 09537065617220e29885 44dd33cc 02 06d09cd0b5d187 "
                   "01 00 01 22bb11aa 00000000 "
                   "00 01 02 22bb11aa 44dd33cc fa000000 "
                   "03 00 00 f6ffffff "
                   "00 01 00 32000000 "
                   "8c000000 e1000000 ecffffff 5f000000 "
                   "02 00 01 64000000 0953746167652077696e 02 02 f1ffffff 0ad0a8d182d180d0b0d184 "
                   "5652 01 03 0200 0100 0000 0300 05 ff 02 ff 03",
                   v1_len);
        auto b2 = enc(sn_both);
        auto bad_ps = b2; bad_ps.back() = 5u;
        rejects<rv::Snapshot>("rivals::Snapshot bad payout_stage", bad_ps);
        auto trunc_ps = b2; trunc_ps.pop_back();
        rejects<rv::Snapshot>("rivals::Snapshot truncated payout_stage", trunc_ps);
    }

    golden_strict("rivals::RelReq", rv::RelReq{7, 3}, "07 03");
    rejects<rv::RelReq>("rivals::RelReq action=0", {0, 1});
    rejects<rv::RelReq>("rivals::RelReq target=4", {7, 4});

    golden_strict("rivals::InfReq", rv::InfReq{3, 0x12345678u, 255}, "03 78563412 ff");
    rejects<rv::InfReq>("rivals::InfReq action=5", {5, 1, 0, 0, 0, 0});
    rejects<rv::InfReq>("rivals::InfReq rival=4", {3, 1, 0, 0, 0, 4});

    golden_strict("rivals::DraftReq", rv::DraftReq{0, 0xAA11BB22u}, "00 22bb11aa");
    rejects<rv::DraftReq>("rivals::DraftReq skip=2", {2, 0, 0, 0, 0});

    rv::Event ev{rv::E_RACE, 1, 3, -40, "War \xE2\x86\x92 \xD0\x9F\xD0\xBE\xD0\xB1\xD0\xB5\xD0\xB4\xD0\xB0"};
    golden_strict("rivals::Event", ev, "04 01 03 d8ffffff 14 57617220e2869220d09fd0bed0b1d0b5d0b4d0b0");
    {
        rv::Event bad = ev;
        bad.code = 7;
        rejects<rv::Event>("rivals::Event code=7", enc(bad));
    }

    // Compatibility helper check
    std::vector<net::FamilyRev> old_f = {{rv::kFamily, 1, 3}};
    std::vector<net::FamilyRev> cur_f = {{rv::kFamily, 1, rv::kMinor}};
    CHECK(!rv::peer_reads(false, cur_f) && !rv::peer_reads(true, old_f) && rv::peer_reads(true, cur_f),
          "rivals::peer_reads family gate");
}

// ---------------------------------------------------------------- wire/rivals_faction.h
void test_wire_rivals_faction()
{
    namespace rf = wire::rivals_faction;
    struct Case {
        const char* name;
        ::rivals::Stage st;
        uint8_t sk;
        const char* hex;
    };
    const Case cases[] = {
        {"rivals_faction::hdr(Cell,ASSIGN)", ::rivals::Stage::Cell, rf::SK_ASSIGN, "00 01"},
        {"rivals_faction::hdr(Space,EMIGRATE)", ::rivals::Stage::Space, rf::SK_EMIGRATE, "04 05"},
        {"rivals_faction::hdr(Civ,CUSTOM)", ::rivals::Stage::Civ, rf::SK_STAGE_CUSTOM, "03 10"},
    };
    for (const auto& c : cases) {
        net::Writer w;
        rf::write_header(w, c.st, c.sk);
        CHECK_GOLDEN_HEX(c.name, w.data, c.hex);
        net::Reader r(w.data.data(), w.data.size());
        ::rivals::Stage st_out = ::rivals::Stage::None;
        uint8_t sk_out = 0;
        CHECK(rf::read_header(r, st_out, sk_out) && r.left() == 0 && st_out == c.st && sk_out == c.sk,
              "%s round-trip", c.name);
    }
    // Rejections
    const std::vector<uint8_t> bad_hdrs[] = {{}, {0}, {5, 1}, {255, 1}, {2, 0}};
    for (const auto& b : bad_hdrs) {
        net::Reader r(b.data(), b.size());
        ::rivals::Stage s = ::rivals::Stage::None;
        uint8_t k = 0;
        CHECK(!rf::read_header(r, s, k), "rivals_faction::read_header rejected %s", to_hex(b).c_str());
    }
    std::vector<net::FamilyRev> old_f = {{rf::kFamily, 1, 2}};
    std::vector<net::FamilyRev> cur_f = {{rf::kFamily, 1, rf::kMinor}};
    CHECK(!rf::peer_reads(true, old_f) && rf::peer_reads(true, cur_f), "rivals_faction::peer_reads");
}

// ---------------------------------------------------------------- wire/space_allies.h + mods/coop/space_allies.h
void test_wire_space_allies_and_cities()
{
    namespace sa = wire::space_allies;
    sa::Raids rd;
    rd.raids = {{0x01000005u, 3}, {0x02000006u, 30}};
    golden_strict("space_allies::Raids(legacy)", rd, "02 05000001 03 06000002 1e");

    rd.announcements = {0x11223344u, 0x55667788u};
    golden_opt("space_allies::Raids(numbered)", rd, "02 05000001 03 06000002 1e 44332211 88776655", 1 + 2 * 5);

    golden_strict("space_allies::Defended(legacy)", sa::Defended{2, 0x01000005u, 0}, "02 05000001");
    golden_opt("space_allies::Defended(numbered)", sa::Defended{2, 0x01000005u, 0xAABBCCDDu}, "02 05000001 ddccbbaa", 5);

    sa::PlaceColony pc{0x03123456u, {-125.5f, 42.25f, 300.75f}};
    golden_strict("space_allies::PlaceColony", pc, "56341203 0000fbc2 00002942 00609643");
    {
        sa::PlaceColony bad = pc;
        bad.pos[1] = NAN;
        rejects<sa::PlaceColony>("space_allies::PlaceColony NaN pos", enc(bad));
    }

    // City blobs v1 (wire/space_map.h) and v2 (mods/coop/space_allies.h)
    wire::space_map::City c1;
    c1.pos[0] = -12.5f; c1.pos[1] = 3.75f; c1.pos[2] = 42.25f;
    c1.rot[0] = 0.5f; c1.rot[1] = -0.5f; c1.rot[2] = 0.5f; c1.rot[3] = 0.5f;
    c1.spice = 12.5f;
    c1.max_size = 10;
    c1.size = 6;
    c1.turrets = 0x1Bu;
    c1.income = -250;
    c1.happy = -0.75f;
    c1.specialty = -1;
    c1.wall = 0x280852F1u;
    c1.name = "New \xD0\x93\xD1\x80\xD0\xB0\xD0\xB4";
    std::vector<uint8_t> bld(wire::space_map::kBuildingBytes);
    for (size_t i = 0; i < bld.size(); i++)
        bld[i] = (uint8_t)((i * 7 + 3) & 0xFF);
    c1.buildings.push_back(bld);

    wire::space_map::City c2;
    c2.pos[0] = 1.0f; c2.pos[1] = -2.0f; c2.pos[2] = 0.5f;
    c2.rot[0] = 0.f; c2.rot[1] = 0.f; c2.rot[2] = 0.f; c2.rot[3] = 1.f;
    c2.spice = 0.0f;
    c2.max_size = 8;
    c2.size = 3;
    c2.turrets = 0x05u;
    c2.income = 480;
    c2.happy = 0.5f;
    c2.specialty = 2;
    c2.wall = 0x11223344u;
    c2.name = "\xE6\x98\x9F\xE5\x9F\x8E";

    std::vector<wire::space_map::City> cities = {c1, c2};
    const char* kCitiesV1Hex =
        "01 02 "
        "000048c1 00007040 00002942 0000003f 000000bf 0000003f 0000003f 00004841 "
        "0a000000 06000000 1b 06ffffff 000040bf ffffffff f1520828 "
        "0c 4e657720d093d180d0b0d0b4 01 "
        "030a11181f262d343b424950575e656c737a81888f969da4abb2b9c0c7ced5dce3eaf1f8ff060d141b222930373e454c535a61686f767d84 "
        "0000803f 000000c0 0000003f 00000000 00000000 00000000 0000803f 00000000 "
        "08000000 03000000 05 e0010000 0000003f 02000000 44332211 "
        "06 e6989fe59f8e 00";
    auto v1 = wire::space_map::put_cities(cities);
    CHECK_GOLDEN_HEX("space_map::cities_v1", v1, kCitiesV1Hex);
    {
        std::vector<wire::space_map::City> back;
        CHECK(wire::space_map::get_cities(v1, back) && back == cities, "cities_v1 round-trip");
        CHECK(wire::space_map::put_cities(back) == v1, "cities_v1 re-encode");
        for (size_t len = 0; len < v1.size(); len++) {
            std::vector<uint8_t> pref(v1.begin(), v1.begin() + len);
            std::vector<wire::space_map::City> tmp;
            CHECK(!wire::space_map::get_cities(pref, tmp), "cities_v1 truncated %zu rejected", len);
        }
        auto trailing = v1;
        trailing.push_back(0x00);
        CHECK(!wire::space_map::get_cities(trailing, back), "cities_v1 trailing byte rejected");
    }

    // City blob v2 with mSummary[14] + mOrnaments (0x34 B)
    spaceallies::CityExtra ex1;
    for (size_t i = 0; i < spaceallies::kCitySummaryCount; i++)
        ex1.summary[i] = (uint16_t)(100 + i * 17);
    std::array<uint8_t, spaceallies::kCityOrnamentBytes> orn{};
    for (size_t i = 0; i < orn.size(); i++)
        orn[i] = (uint8_t)((i * 11 + 5) & 0xFF);
    ex1.ornaments.push_back(orn);

    spaceallies::CityExtra ex2;
    ex2.summary[0] = 7;
    ex2.summary[13] = 0xBEEFu;

    std::vector<spaceallies::CityExtra> extras = {ex1, ex2};
    const std::string kCitiesV2Hex =
        std::string("02 c2000000 ") + kCitiesV1Hex +
        " 6400 7500 8600 9700 a800 b900 ca00 db00 ec00 fd00 0e01 1f01 3001 4101 0100 "
        "05101b26313c47525d68737e89949faab5c0cbd6e1ecf7020d18232e39444f5a65707b86919ca7b2bdc8d3dee9f4ff0a15202b36 "
        "0700 0000 0000 0000 0000 0000 0000 0000 0000 0000 0000 0000 0000 efbe 0000";
    auto v2 = spaceallies::put_cities_v2(cities, extras, true);
    CHECK_GOLDEN_HEX("spaceallies::cities_v2", v2, kCitiesV2Hex.c_str());
    {
        std::vector<wire::space_map::City> back_c;
        std::vector<spaceallies::CityExtra> back_e;
        bool is_v2 = false;
        CHECK(spaceallies::get_cities_v2(v2, back_c, back_e, &is_v2) && is_v2 && back_c == cities && back_e == extras,
              "cities_v2 round-trip");
        CHECK(spaceallies::put_cities_v2(back_c, back_e, true) == v2, "cities_v2 re-encode");
        CHECK(spaceallies::put_cities_v2(cities, extras, false) == v1, "cities_v2 use_v2=false emits v1");
        CHECK(spaceallies::downgrade_cities_to_v1(v2) == v1, "cities_v2 downgrade equals v1");
        // v1 blob read through get_cities_v2
        bool is_v2_from_v1 = true;
        CHECK(spaceallies::get_cities_v2(v1, back_c, back_e, &is_v2_from_v1) && !is_v2_from_v1 && back_c == cities &&
                  back_e.empty(),
              "cities_v2 reads legacy v1");
        for (size_t len = 0; len < v2.size(); len++) {
            std::vector<uint8_t> pref(v2.begin(), v2.begin() + len);
            CHECK(!spaceallies::get_cities_v2(pref, back_c, back_e, &is_v2), "cities_v2 truncated %zu rejected", len);
        }
        auto trailing = v2;
        trailing.push_back(0xAA);
        CHECK(!spaceallies::get_cities_v2(trailing, back_c, back_e, &is_v2), "cities_v2 trailing byte rejected");
        auto bad_ver = v2;
        bad_ver[0] = 3;
        CHECK(!spaceallies::get_cities_v2(bad_ver, back_c, back_e, &is_v2), "cities_v2 version 3 rejected");
    }
}

// ---------------------------------------------------------------- wire/shared_res.h
void test_wire_shared_res()
{
    namespace sr = wire::shared_res;
    sr::Res r;
    r.id = 2;
    r.v = 1234.5;
    r.has_acks = true;
    r.acks = {{1, 0x10203040u}, {3, 0x00000099u}};
    r.has_causes = true;
    r.causes = {{0, 125.5}, {2, -37.25}};
    golden_opt("shared_res::Res(full)", r,
               "02 00000000004a9340 02 01 40302010 03 99000000 02 00 0000000000605f40 02 0000000000a042c0", 9);
    {
        sr::Res bad = r;
        bad.v = NAN;
        rejects<sr::Res>("shared_res::Res NaN", enc(bad));
    }

    sr::ResAdd ra{1, -37.25, true, 0x01020304u};
    golden_opt("shared_res::ResAdd(seq)", ra, "01 0000000000a042c0 04030201", 9);
    {
        sr::ResAdd bad = ra;
        bad.v = -INFINITY;
        rejects<sr::ResAdd>("shared_res::ResAdd -Inf", enc(bad));
    }
}

// ---------------------------------------------------------------- wire/creature_social.h
void test_wire_creature_social()
{
    namespace cs = wire::creature_social;
    golden_opt("creature_social::Engage(full)", cs::Engage{0x1234u, true, 3u, true, 0x0055u}, "04 3412 03 5500", 3);
    golden_opt("creature_social::Cancel(seq)", cs::Cancel{0x0042u, 0x0109u}, "0b 4200 0901", 3);
    golden_opt("creature_social::Act(full)", cs::Act{0x0011u, 0x00000004u, true, 0x11223344u, 3.75f, 0x0077u},
               "00 1100 04000000 44332211 00007040 7700", 7);
    golden_opt("creature_social::Prompt(seq)", cs::Prompt{0x0007u, 2u, 4u, 0x11u, 0x22u, 0x33u, 0x00CCu},
               "05 0700 02 04 11000000 22000000 33000000 cc00", 17);
    golden_opt("creature_social::Progress(seq)", cs::Progress{0x0009u, 3u, 5u, 0x00DDu}, "01 0900 03 05 dd00", 5);
    golden_opt("creature_social::Result(seq)", cs::Result{0x000Fu, 2u, true, 0x05A5B7A1u, 42.25f, 0x00EEu},
               "02 0f00 02 01 a1b7a505 00002942 ee00", 13);
    {
        cs::Result bad{1u, 1u, true, 1u, 10000.f, 1u};
        rejects<cs::Result>("creature_social::Result dna>=10000", enc(bad));
    }
}

// ---------------------------------------------------------------- wire/tribe_anim.h
void test_wire_tribe_anim()
{
    namespace ta = wire::tribe_anim;
    golden_strict("tribe_anim::Wait(GAMEOVER)", ta::Wait{ta::K_GAMEOVER, 2u}, "14 02");
    golden_strict("tribe_anim::Wait(HOST_PAUSE)", ta::Wait{ta::K_HOST_PAUSE, 1u}, "15 01");

    ta::Air air;
    air.v = {{0x0005u, 3.75f}, {0x1234u, -0.5f}};
    golden_strict("tribe_anim::Air", air, "09 02 0500 00007040 3412 000000bf");
    {
        ta::Air bad = air;
        bad.v[0].second = NAN;
        rejects<ta::Air>("tribe_anim::Air NaN", enc(bad));
    }

    ta::Hold h_item;
    h_item.with_item = true;
    h_item.v = {{0x0007u, 0x04C6CB02u, 3u}, {0x0008u, 0x11223344u, 9u}};
    golden_strict("tribe_anim::Hold(with_item)", h_item, "0c 02 0700 02cbc604 03 0800 44332211 09");

    ta::Hold h_end;
    h_end.with_item = false;
    h_end.v = {{0x0007u, 0u, 0u}};
    golden_strict("tribe_anim::Hold(end)", h_end, "0b 01 0700 00000000");
}

// ---------------------------------------------------------------- wire/tribe_cmd.h
void test_wire_tribe_cmd()
{
    namespace tc = wire::tribe_cmd;
    tc::Command act;
    act.kind = 2;
    act.ids = {10, 20, 300};
    act.action = -5;
    act.target = {2, 0x0011u, 0x018EB4B7u, {-12.5f, 3.75f, 42.25f}};
    act.pos = {0.25f, -0.75f, 100.0f};
    golden_strict("tribe_cmd::Command(action)", act,
                  "02 03 0a00 1400 2c01 fbffffff 02 1100 b7b48e01 "
                  "000048c1 00007040 00002942 0000803e 000040bf 0000c842");

    tc::Command mv;
    mv.kind = tc::kKindMoveTool;
    mv.ids = {7};
    mv.action = 3;
    mv.target = {2, 0, 0x018C8F0Cu, {1.5f, -2.0f, 0.5f}};
    mv.pos = {-125.5f, 0.25f, 300.75f};
    mv.has_move_ext = true;
    mv.rot = {0.5f, -0.5f, 0.5f, 0.5f};
    mv.has_final = true;
    mv.is_final = true;
    golden_opt("tribe_cmd::Command(move_tool)", mv,
               "08 01 0700 03000000 02 0000 0c8f8c01 "
               "0000c03f 000000c0 0000003f 0000fbc2 0000803e 00609643 "
               "0000003f 000000bf 0000003f 0000003f 01",
               enc(mv).size() - 1);
}

// ---------------------------------------------------------------- wire/space_badges.h
void test_wire_space_badges()
{
    namespace sb = wire::space_badges;
    sb::Badges b;
    b.badge = {{0x58B78701u, 3}, {0x12345678u, 16}};
    b.stage = {{0x58B78701u, -2}, {0x0000ABCDu, 7}};
    b.event = {{2u, 42}, {9u, -100}};
    b.card = 0xC0DEBABEu;

    sb::Table tbl;
    tbl.to = 0; tbl.serial = 0x00000105u; tbl.fresh = true; tbl.b = b;
    golden_strict("space_badges::Table", tbl,
                  "00 05010000 01 "
                  "0200 0187b758 03000000 78563412 10000000 "
                  "0200 0187b758 feffffff cdab0000 07000000 "
                  "0200 02000000 2a000000 09000000 9cffffff bebadec0");

    sb::Kept kept;
    kept.to = 2; kept.serial = 0x00000106u; kept.have = true; kept.b = b;
    golden_strict("space_badges::Kept(have)", kept,
                  "02 06010000 01 "
                  "0200 0187b758 03000000 78563412 10000000 "
                  "0200 0187b758 feffffff cdab0000 07000000 "
                  "0200 02000000 2a000000 09000000 9cffffff bebadec0");

    sb::Kept none;
    none.to = 2; none.serial = 0; none.have = false;
    golden_strict("space_badges::Kept(none)", none, "02 00000000 00");

    sb::Done done;
    done.to = 0; done.serial = 0x00000106u;
    golden_strict("space_badges::Done", done, "00 06010000");
}

// ---------------------------------------------------------------- wire/space_contracts.h
void test_wire_space_contracts()
{
    namespace sc = wire::space_contracts;
    sc::State st;
    st.id = 0x00000077u; st.type = sc::kTypeArmada; st.state = 2; st.reason = 1; st.needed = 3;
    st.money = 250000u; st.tool = 0x12345678u; st.secs = 180u;
    st.crew = {0, 1, 3};
    st.targets = {{0x00000042u, 1, 0x02000042u}, {0x00000099u, 0, 0x01000099u}};
    st.wave = 2; st.waves = 4; st.left = 3; st.up = 5;
    golden_strict("space_contracts::State", st,
                  "77000000 01 02 01 03 90d00300 78563412 b4000000 "
                  "03 00 01 03 02 42000000 01 42000002 99000000 00 99000001 02 04 03 05");
    golden_strict("space_contracts::Accept", sc::Accept{0x00000077u}, "77000000");
    golden_strict("space_contracts::Result", sc::Result{0x77u, 1, 0, 250000u, 0x12345678u, sc::kTypeArmada, {0, 1, 3}},
                  "77000000 01 00 90d00300 78563412 01 03 00 01 03");
}

// ---------------------------------------------------------------- wire/space_core.h
void test_wire_space_core()
{
    namespace sc = wire::space_core;
    golden_strict("space_core::Down", sc::Down{1, 20}, "01 14");
    golden_strict("space_core::Raid", sc::Raid{0x03000042u, 5}, "42000003 05");

    sc::Mission m;
    m.reward = 1500.5f;
    m.tools = {{{0x11u, 0x22u, 0x33u}}, {{0x44u, 0x55u, 0x66u}}};
    m.mission_id = 0x398ACA5Eu;
    m.owner_pol = 0x11223344u;
    m.source_planet = 0x02000042u;
    m.mission_flags = 0x00000088u;
    golden_opt("space_core::Mission(1.9)", m,
               "0090bb44 02 11000000 22000000 33000000 44000000 55000000 66000000 "
               "5eca8a39 44332211 42000002 88000000",
               5 + 2 * 12);

    golden_strict("space_core::Terra", sc::Terra{0x01000009u, {-0.5f, 0.25f, 1.5f}},
                  "09000001 000000bf 0000803e 0000c03f");
    golden_strict("space_core::TerraRec", sc::TerraRec{0x0200000Au, {0.75f, -0.25f, 10.0f}},
                  "0a000002 0000403f 000080be 00002041");
    golden_strict("space_core::Gift", sc::Gift{2, {{0xAAu, 0xBBu, 0xCCu}}, -7},
                  "02 aa000000 bb000000 cc000000 f9ffffff");

    sc::Sculpt sculp;
    sculp.place = 0x01000001u;
    sculp.effect = 0xDEADBEEFu;
    for (size_t i = 0; i < sc::kSculptBytes; i++)
        sculp.xf[i] = (uint8_t)((i * 3 + 1) & 0xFF);
    golden_strict("space_core::Sculpt", sculp,
                  "01000001 efbeadde "
                  "0104070a0d101316191c1f2225282b2e3134373a3d404346494c4f5255585b5e6164676a6d707376797c7f8285888b8e9194979a9da0a3a6");

    golden_strict("space_core::Colour", sc::Colour{0x01000001u, 2u, 0xFF112233u, 0xFF445566u},
                  "01000001 02000000 332211ff 665544ff");
    golden_strict("space_core::AdvMission",
                  sc::AdvMission{0x11223344u, 0x55667788u, 0x01000010u, 0x02000020u, 0xAABBCCDDu},
                  "44332211 88776655 10000001 20000002 ddccbbaa");
    golden_strict("space_core::MissionClaim", sc::MissionClaim{0x11223344u, 0x02000042u, 0x398ACA5Eu, 1u},
                  "44332211 42000002 5eca8a39 01");
}

// ---------------------------------------------------------------- wire/space_diplomacy.h
void test_wire_space_diplomacy()
{
    namespace sd = wire::space_diplomacy;
    const std::string utf8_emp = "Grox \xD0\x98\xD0\xBC\xD0\xBF";
    golden_strict("space_diplomacy::Event", sd::Event{0x0A0B0C0Du, 1, 0x77u, -0.75f, utf8_emp},
                  "0d0c0b0a 01 77000000 000040bf 0b 47726f7820d098d0bcd0bf");
    golden_strict("space_diplomacy::State", sd::State{0x0A0B0C0Du, 0, 2, utf8_emp},
                  "0d0c0b0a 00 02 0b 47726f7820d098d0bcd0bf");

    sd::Snap sn;
    sn.last = 1;
    sn.reply_to = 2;
    sn.recs = {
        {0x00000100u, 0x31u, {{7u, 1.5f}, {9u, -3.75f}}},
        {0x00000200u, 0x00u, {}},
    };
    golden_strict("space_diplomacy::Snap", sn,
                  "01 02 0200 00010000 31000000 02 07000000 0000c03f 09000000 000070c0 00020000 00000000 00");
    golden_strict("space_diplomacy::Ask", sd::Ask{}, "");
    golden_strict("space_diplomacy::Contact", sd::Contact{0x0A0B0C0Du, 2, utf8_emp},
                  "0d0c0b0a 02 0b 47726f7820d098d0bcd0bf");
    golden_strict("space_diplomacy::Tribute", sd::Tribute{0x0A0B0C0Du, sd::Tribute::kPaid, utf8_emp},
                  "0d0c0b0a 02 0b 47726f7820d098d0bcd0bf");
}

// ---------------------------------------------------------------- wire/space_eco.h
void test_wire_space_eco()
{
    namespace se = wire::space_eco;
    se::Eco eco;
    eco.planet = 0x02460035u;
    eco.plants = {
        {{{0x8C9D0727u, 0x438F6347u, 0x40666200u}}, {-12.5f, 3.75f, 0.25f}},
        {{{0x11223344u, 0x438F6347u, 0x40666200u}}, {0.0f, -0.5f, 42.25f}},
    };
    eco.animals = {
        {{{0x0654E276u, 0x2B978C46u, 0x40626200u}}, {1.5f, -2.0f, 0.5f}},
    };
    golden_strict("space_eco::Eco", eco,
                  "35004602 02 "
                  "27079d8c 47638f43 00626640 000048c1 00007040 0000803e "
                  "44332211 47638f43 00626640 00000000 000000bf 00002942 "
                  "01 76e25406 468c972b 00626240 0000c03f 000000c0 0000003f");
}

// ---------------------------------------------------------------- wire/space_finale.h
void test_wire_space_finale()
{
    namespace sf = wire::space_finale;
    golden_strict("space_finale::State", sf::State{2, 0x05u, 0x00001234u, 0x00005678u, 13.375f},
                  "02 05 34120000 78560000 00005641");
    golden_strict("space_finale::Wait", sf::Wait{}, "");
    golden_strict("space_finale::Reached", sf::Reached{}, "");
}

// ---------------------------------------------------------------- wire/space_map.h
void test_wire_space_map()
{
    namespace sm = wire::space_map;
    spacemap::Colony c1;
    c1.planet = 0x02001234u;
    c1.name = "Terra \xD0\x90";
    c1.star_name = "Sol \xE2\x98\x85";
    c1.spice[0] = 0x11u; c1.spice[1] = 0x22u; c1.spice[2] = 0x33u;
    c1.spice_name = "Purple";
    c1.cities = 3;
    c1.home = true;

    spacemap::Colony c2;
    c2.planet = 0x01005678u;
    c2.name = "Outpost";
    c2.star_name = "Vega";
    c2.spice[0] = 0xAAu; c2.spice[1] = 0xBBu; c2.spice[2] = 0xCCu;
    c2.spice_name = "Red";
    c2.cities = 1;
    c2.home = false;

    sm::Roster r0;
    r0.version = 19; r0.part = 0; r0.parts = 2;
    r0.head.home_star = 0x00001234u;
    r0.head.home_planet = 0x02001234u;
    r0.head.place = 0x80005678u;
    r0.head.galaxy_pos = {-12.5f, 3.75f, 42.25f};
    r0.head.empire_name = "Emp \xD0\xA1\xD0\xBE\xD1\x8E\xD0\xB7";
    r0.head.star_now_name = "Vega";
    r0.head.color = 0xFF11AA22u;
    r0.head.political_id = 0x00000099u;
    r0.head.money = -500;
    r0.colonies = {c1, c2};
    golden_strict("space_map::Roster(part0)", r0,
                  "13000000 00 02 34120000 34120002 78560080 000048c1 00007040 00002942 "
                  "0c 456d7020d0a1d0bed18ed0b7 04 56656761 22aa11ff 99000000 0cfeffff "
                  "02 "
                  "34120002 08 546572726120d090 07 536f6c20e29885 11000000 22000000 33000000 06 507572706c65 0300 01 "
                  "78560001 07 4f7574706f7374 04 56656761 aa000000 bb000000 cc000000 03 526564 0100 00");

    sm::Roster r1;
    r1.version = 19; r1.part = 1; r1.parts = 2;
    r1.colonies = {c2};
    golden_strict("space_map::Roster(part1)", r1,
                  "13000000 01 02 01 78560001 07 4f7574706f7374 04 56656761 aa000000 bb000000 cc000000 03 526564 0100 00");

    golden_strict("space_map::RosterReq", sm::RosterReq{}, "");
    golden_strict("space_map::Kept", sm::Kept{2, {0x01000005u, 0x02000006u, 0x03000007u}},
                  "02 03 05000001 06000002 07000003");
    golden_strict("space_map::KeptDone", sm::KeptDone{{0x01000005u, 0x02000006u}}, "02 05000001 06000002");
    {
        // space 1.14 (BUG-2124 / BUG-2126): optional 11-byte correlation tag suffix on Kept & KeptDone
        sm::Kept kt{2, {0x01000005u, 0x02000006u}, true, 0x11223344u, 1u, 2u};
        const auto ktb = enc(kt);
        const size_t kt_base = ktb.size() - sm::kKeptTagBytes;
        golden_opt("space_map::Kept(1.14 tagged)", kt,
                   "02 02 05000001 06000002 4b54 01 44332211 0100 0200", kt_base);
        {
            net::Reader rb(ktb.data(), kt_base);
            sm::Kept leg{};
            CHECK(leg.read(rb) && !leg.has_tag && leg.planets.size() == 2,
                  "space_map::Kept base prefix decodes as legacy untagged");
            for (size_t len = kt_base + 1; len < ktb.size(); len++)
                rejects<sm::Kept>("space_map::Kept truncated tag", std::vector<uint8_t>(ktb.begin(), ktb.begin() + len));
        }

        sm::KeptDone dt{{0x01000005u, 0x02000006u}, true, 0x11223344u, 1u, 2u};
        const auto dtb = enc(dt);
        const size_t dt_base = dtb.size() - sm::kKeptTagBytes;
        golden_opt("space_map::KeptDone(1.14 tagged)", dt,
                   "02 05000001 06000002 4b54 01 44332211 0100 0200", dt_base);
        {
            net::Reader rb(dtb.data(), dt_base);
            sm::KeptDone leg{};
            CHECK(leg.read(rb) && !leg.has_tag && leg.failed.size() == 2,
                  "space_map::KeptDone base prefix decodes as legacy untagged");
            for (size_t len = dt_base + 1; len < dtb.size(); len++)
                rejects<sm::KeptDone>("space_map::KeptDone truncated tag",
                                      std::vector<uint8_t>(dtb.begin(), dtb.begin() + len));
        }
    }

    sm::ColonyPart cp;
    cp.to = spaceallies::encode_partner_city_to(2); // 0x82 partner broadcast flag
    cp.planet = 0x01460035u;
    cp.hash = 0xAABBCCDDu;
    cp.total = 10;
    cp.offset = 4;
    cp.bytes = {0xDE, 0xAD, 0xBE, 0xEF, 0x42};
    golden_strict("space_map::ColonyPart", cp, "82 35004601 ddccbbaa 0a00 0400 0500 deadbeef42");
}

// ---------------------------------------------------------------- wire/space_planets.h
void test_wire_space_planets()
{
    namespace sp = wire::space_planets;
    sp::Spice s;
    s.pol = 0x00000077u;
    s.colonies = {
        {0x01000005u, {1.5f, 12.5f, 0.25f}},
        {0x02000006u, {}},
    };
    golden_strict("space_planets::Spice", s, "77000000 02 05000001 03 0000c03f 00004841 0000803e 06000002 00");
    golden_strict("space_planets::SpiceTaken", sp::SpiceTaken{0x77u, 0x01000005u, {0.5f, 3.75f, 0.0f}},
                  "77000000 05000001 03 0000003f 00007040 00000000");
    golden_strict("space_planets::StarGen", sp::StarGen{0x008AC027u, 0x03u, {0x38u, 0x02u, 0x3Fu}},
                  "27c08a00 03 38000000 02000000 3f000000");
    golden_strict("space_planets::StarSpecies", sp::StarSpecies{0x008AC027u, {{0x0654E276u, 0x2B978C46u, 0x40626200u}}},
                  "27c08a00 76e25406 468c972b 00626240");
    golden_strict("space_planets::SolarOrbits",
                  sp::SolarOrbits{0x008AC027u, {{0x018AC027u, -12.5f, 3.75f, 0.25f}, {0x028AC027u, 0.0f, -0.5f, 42.25f}}},
                  "27c08a00 02 27c08a01 000048c1 00007040 0000803e 27c08a02 00000000 000000bf 00002942");
}

// ---------------------------------------------------------------- wire/space_rivalry.h
void test_wire_space_rivalry()
{
    namespace sr = wire::space_rivalry;
    sr::State st;
    st.rivals = true; st.split = 7; st.total = 50000; st.share = 12500; st.merge = 3;
    st.credits = {{0, 18000}, {1, -250}};
    st.rels = {{0, 1, 2}, {1, 2, 1}};
    st.props = {{1, 0, 2}, {2, 3, 1}};
    golden_strict("space_rivalry::State", st,
                  "01 0700 50c30000 d4300000 0300 02 00 50460000 01 06ffffff 02 000102 010201 02 010002 020301");
    golden_strict("space_rivalry::Req", sr::Req{5, 2}, "05 02");
    golden_strict("space_rivalry::Event", sr::Event{5, 1, 2}, "05 01 02");
    golden_strict("space_rivalry::Hit", sr::Hit{2, 42.25f, -3, {-0.5f, 0.5f, 0.5f}},
                  "02 00002942 fdffffff 000000bf 0000003f 0000003f");
    golden_strict("space_rivalry::Money", sr::Money{-12345}, "c7cfffff");
    golden_strict("space_rivalry::MergeFix", sr::MergeFix{-3000}, "48f4ffff");
    golden_strict("space_rivalry::Ask", sr::Ask{}, "");
    golden_strict("space_rivalry::Set", sr::Set{2, 3, 99999}, "02 03 9f860100");
}

// ---------------------------------------------------------------- wire/space_trade.h
void test_wire_space_trade()
{
    namespace st = wire::space_trade;
    const wire::Key3 key{{0x11223344u, 0x55667788u, 0x99AABBCCu}};

    st::Tool tool;
    tool.to = 2; tool.id = 0x100u; tool.key = key; tool.n = 15; tool.name = "Bomb \xE2\x98\x85";
    golden_strict("space_trade::Tool", tool,
                  "02 00010000 44332211 88776655 ccbbaa99 0f000000 08 426f6d6220e29885");

    st::ToolAck ta;
    ta.to = 1; ta.id = 0x100u; ta.got = 10; ta.back = 5;
    golden_strict("space_trade::ToolAck", ta, "01 00010000 0a000000 05000000");

    st::Sell sell;
    sell.to = 2; sell.id = 0x101u; sell.planet = 0x01000007u; sell.key = key; sell.n = 10; sell.price = 4500;
    sell.name = "\xD0\x9F\xD1\x80\xD1\x8F\xD0\xBD";
    golden_strict("space_trade::Sell", sell,
                  "02 01010000 07000001 44332211 88776655 ccbbaa99 0a000000 94110000 08 d09fd180d18fd0bd");

    st::Offer off;
    static_cast<st::Sell&>(off) = sell;
    golden_strict("space_trade::Offer", off,
                  "02 01010000 07000001 44332211 88776655 ccbbaa99 0a000000 94110000 08 d09fd180d18fd0bd");

    st::SellAck sa;
    sa.to = 1; sa.id = 0x101u; sa.got = 10;
    golden_strict("space_trade::SellAck", sa, "01 01010000 0a000000");

    st::OfferAck oa;
    oa.to = 1; oa.id = 0x102u; oa.got = 0; oa.reason = 2;
    golden_strict("space_trade::OfferAck", oa, "01 02010000 00000000 02");

    st::OfferCancel oc;
    oc.to = 2; oc.id = 0x102u;
    golden_strict("space_trade::OfferCancel", oc, "02 02010000");

    st::Inv inv;
    inv.slots = 12;
    inv.items = {{2, key, 1, 9}, {4, {{0x1u, 0x2u, 0x3u}}, 77, -1}};
    st::InvMsg im;
    im.to = 0; im.id = 9; im.fresh = true; im.inv = inv;
    golden_strict("space_trade::InvMsg", im,
                  "00 09000000 01 0c00 0200 "
                  "02 44332211 88776655 ccbbaa99 01000000 09000000 "
                  "04 01000000 02000000 03000000 4d000000 ffffffff");

    st::InvKept ik;
    ik.to = 2; ik.id = 10; ik.have = true; ik.inv = inv;
    golden_strict("space_trade::InvKept(have)", ik,
                  "02 0a000000 01 0c00 0200 "
                  "02 44332211 88776655 ccbbaa99 01000000 09000000 "
                  "04 01000000 02000000 03000000 4d000000 ffffffff");

    st::InvKept ik0;
    ik0.to = 2; ik0.id = 0; ik0.have = false;
    golden_strict("space_trade::InvKept(none)", ik0, "02 00000000 00");

    st::InvDone idn;
    idn.to = 0; idn.id = 10; idn.has_counts = true; idn.restored = 5; idn.failed = 1;
    golden_opt("space_trade::InvDone(counts)", idn, "00 0a000000 0500 0100", 5);
}

// ---------------------------------------------------------------- wire/space_ufo.h
void test_wire_space_ufo()
{
    namespace su = wire::space_ufo;
    su::LeadState ls{2, 0x01654C05u, 0x80000042u, {0x07, 0x00, 0xAA, 0xBB, 0xCC}};
    golden_strict("space_ufo::LeadState", ls, "00 02 054c6501 42000080 0500 0700aabbcc");

    su::LeadHit lh{2, 0x01654C05u, 0x80000042u, 3, 0x0015u, 42.25f, -2, {-0.5f, 0.25f, 0.75f}};
    golden_strict("space_ufo::LeadHit", lh,
                  "01 02 054c6501 42000080 03 1500 00002942 feffffff 000000bf 0000803e 0000403f");

    su::LeadDamage ld{2, 0x01654C05u, 0x41000009u, 3, 13.375f, -1, {0.5f, -0.5f, 0.5f}, 0x0007u};
    golden_strict("space_ufo::LeadDamage", ld,
                  "02 02 054c6501 09000041 03 00005641 ffffffff 0000003f 000000bf 0000003f 0700");

    su::Leads lds{{{0x01654C05u, 0x80000042u, 2}, {0x01654C05u, 0x41000009u, 3}}};
    golden_strict("space_ufo::Leads", lds, "03 02 054c6501 42000080 02 054c6501 09000041 03");
}

// ---------------------------------------------------------------- net/lobby.h
void test_net_lobby()
{
    std::vector<net::LobbyEntry> entries = {
        {3, true, 70000, 3, 0xBEEFu}, // rtt > 0xFFFE clamps to 0xFFFF
        {0, true, 42, 1, 0x0000u},
        {1, false, -1, 2, 0x0123u},   // rtt -1 -> 0xFFFF
    };

    // 1. Sorted (fix=true), no role_acks
    {
        net::Writer w;
        net::write_lobby(w, entries, true, false);
        CHECK_GOLDEN_HEX("net::lobby(sorted)", w.data, "03 00012a00 0100ffff 0301ffff 01 02 03");

        net::Reader r(w.data.data(), w.data.size());
        std::vector<net::LobbyEntry> out;
        bool has_roles = false, has_acks = true;
        CHECK(net::read_lobby(r, out, has_roles, true, &has_acks) && r.left() == 0, "lobby(sorted) read");
        CHECK(has_roles && !has_acks && out.size() == 3, "lobby(sorted) flags");
        CHECK(out[0].id == 0 && out[0].ready && out[0].rtt == 42 && out[0].role == 1, "lobby(sorted)[0]");
        CHECK(out[1].id == 1 && !out[1].ready && out[1].rtt == -1 && out[1].role == 2, "lobby(sorted)[1]");
        CHECK(out[2].id == 3 && out[2].ready && out[2].rtt == -1 && out[2].role == 3, "lobby(sorted)[2]");
        net::Writer w2;
        net::write_lobby(w2, out, true, false);
        CHECK(w2.data == w.data, "lobby(sorted) re-encode");

        // Truncation inside main table (0 .. 1 + 3*4 - 1 = 12 bytes) must be rejected
        for (size_t len = 0; len < 1 + 3 * 4; len++) {
            net::Reader tr(w.data.data(), len);
            std::vector<net::LobbyEntry> bad;
            bool hr = false;
            CHECK(!net::read_lobby(tr, bad, hr, true), "lobby(sorted) cut %zu rejected", len);
        }
        // Main table without roles: accepted with has_roles == false
        net::Reader rnorole(w.data.data(), 1 + 3 * 4);
        std::vector<net::LobbyEntry> nor;
        bool hr = true;
        CHECK(net::read_lobby(rnorole, nor, hr, true) && !hr && nor.size() == 3, "lobby legacy without roles");
    }

    // 2. Sorted (fix=true), with trailing role_ack (BUG-1989)
    {
        net::Writer w;
        net::write_lobby(w, entries, true, true);
        CHECK_GOLDEN_HEX("net::lobby(sorted+acks)", w.data,
                         "03 00012a00 0100ffff 0301ffff 01 02 03 0000 2301 efbe");

        net::Reader r(w.data.data(), w.data.size());
        std::vector<net::LobbyEntry> out;
        bool has_roles = false, has_acks = false;
        CHECK(net::read_lobby(r, out, has_roles, true, &has_acks) && r.left() == 0, "lobby(acks) read");
        CHECK(has_roles && has_acks && out.size() == 3, "lobby(acks) flags");
        CHECK(out[0].role_ack == 0x0000u && out[1].role_ack == 0x0123u && out[2].role_ack == 0xBEEFu, "lobby(acks) vals");
        net::Writer w2;
        net::write_lobby(w2, out, true, true);
        CHECK(w2.data == w.data, "lobby(acks) re-encode");
    }

    // 3. Unsorted (fix=false) preserving wire order
    {
        std::vector<net::LobbyEntry> uns = {{2, true, 15, 3, 0}, {0, false, 8, 1, 0}};
        net::Writer w;
        net::write_lobby(w, uns, false, false);
        CHECK_GOLDEN_HEX("net::lobby(unsorted)", w.data, "02 02010f00 00000800 03 01");

        net::Reader r(w.data.data(), w.data.size());
        std::vector<net::LobbyEntry> out;
        bool has_roles = false;
        CHECK(net::read_lobby(r, out, has_roles, true) && r.left() == 0 && has_roles, "lobby(unsorted) read fix=true");
        CHECK(out.size() == 2 && out[0].id == 2 && out[0].role == 3 && out[1].id == 0 && out[1].role == 1,
              "lobby(unsorted) preserves role order");
    }
}

// ---------------------------------------------------------------- net/sreport.h
template <class T>
void golden_sreport(const char* name, uint8_t kind, const T& x, const char* want_hex)
{
    auto b = enc(x);
    CHECK_GOLDEN_HEX(name, b, want_hex);
    CHECK(!b.empty() && b[0] == kind, "%s: leading kind byte %u != %u", name, b.empty() ? 0u : (unsigned)b[0],
          (unsigned)kind);

    net::Reader r(b.data() + 1, b.size() - 1);
    T y{};
    CHECK(y.read(r), "%s: golden bytes rejected after kind byte", name);
    CHECK(r.left() == 0, "%s: %zu bytes left after read()", name, r.left());
    auto re = enc(y);
    CHECK(re == b, "%s: re-encoded bytes differ", name);

    for (size_t len = 0; len < b.size() - 1; len++) {
        net::Reader tr(b.data() + 1, len);
        T z{};
        CHECK(!z.read(tr), "%s: truncated body %zu/%zu accepted", name, len, b.size() - 1);
    }
}

void test_net_sreport()
{
    namespace sr = net::sreport;
    golden_sreport("sreport::Ask", sr::kAsk, sr::Ask{0x11223344u, "Host-\xD0\xAF"}, "01 44332211 07 486f73742dd0af");
    golden_sreport("sreport::Answer", sr::kAnswer, sr::Answer{0x11223344u, 1u, 123456u}, "02 44332211 01 40e20100");
    {
        std::vector<uint8_t> bad = {0x44, 0x33, 0x22, 0x11, 2, 0, 0, 0, 0};
        net::Reader r(bad.data(), bad.size());
        sr::Answer a;
        CHECK(!a.read(r), "sreport::Answer send=2 rejected");
    }

    sr::Piece pc;
    pc.round = 0x11223344u;
    pc.offset = 2000u;
    pc.own = {0x50, 0x4B, 0x03, 0x04, 0xAA, 0xBB};
    pc.data = pc.own.data();
    pc.n = (uint16_t)pc.own.size();
    golden_sreport("sreport::Piece", sr::kChunk, pc, "03 44332211 d0070000 0600 504b0304aabb");
    {
        net::Writer bad0;
        bad0.u32(1); bad0.u32(0); bad0.u16(0);
        net::Reader r0(bad0.data.data(), bad0.data.size());
        sr::Piece p0;
        CHECK(!p0.read(r0), "sreport::Piece n=0 rejected");
    }

    golden_sreport("sreport::Done", sr::kDone, sr::Done{0x11223344u, 0xCBF43926u}, "04 44332211 2639f4cb");
    golden_sreport("sreport::Stop", sr::kStop, sr::Stop{0x11223344u, sr::Why::Malformed}, "05 44332211 02");
}

// ---------------------------------------------------------------- fields_wire.h
void test_fields_wire()
{
    fields_wire::Batch b;
    b.kind = 3;
    b.fids = {1, 4, 7};
    b.ids = {0x0010u, 0x0200u};
    b.vals = {-12.5f, 3.75f, 0.25f, 42.25f, -0.5f, 100.0f};
    auto pkts = fields_wire::encode(b);
    CHECK(pkts.size() == 1, "fields_wire single packet");
    if (!pkts.empty()) {
        CHECK_GOLDEN_HEX("fields_wire::Batch", pkts[0].data,
                         "03 03 010407 0200 1000 000048c1 00007040 0000803e 0002 00002942 000000bf 0000c842");
        net::Reader r(pkts[0].data.data(), pkts[0].data.size());
        fields_wire::Batch y;
        CHECK(fields_wire::decode(r, y) && r.left() == 0 && y.kind == b.kind && y.fids == b.fids && y.ids == b.ids &&
                  y.vals == b.vals,
              "fields_wire round-trip");
        for (size_t len = 0; len < pkts[0].data.size(); len++) {
            net::Reader tr(pkts[0].data.data(), len);
            fields_wire::Batch z;
            CHECK(!fields_wire::decode(tr, z), "fields_wire cut %zu rejected", len);
        }
    }
}

void test_dna()
{
    using dna_ledger::Cause;
    net::Writer w;
    wire::dna::write(w, 100.f, {{Cause::Host, 0, 1.f}, {Cause::Hunt, 2, 12.f},
                                 {Cause::Earned, 1, 3.5f}, {Cause::Owed, 3, 4.f}},
                     2, {true, dna_own::kFlagOwn, 128.f, 0x12345678});
    CHECK_GOLDEN_HEX("MSG_DNA", w.data, "0000c842 04 0100 0000803f 0202 00004041 "
                                        "0301 00006040 0403 00008040 02 01 00000043 78563412");
    net::Reader r(w.data.data(), w.size());
    wire::dna::Total t;
    CHECK(t.read(r) && !r.left() && t.parts.size() == 4 && t.parts[1].cause == Cause::Hunt &&
          t.parts[1].player == 2 && t.parts[1].amount == 12.f && t.tail.world == 0x12345678,
          "MSG_DNA: lost a ledger part or world");
}

// ---------------------------------------------------------------- net/protocol.h (header-only core structs)
void test_net_protocol()
{
    net::DiscoverReply dr;
    dr.proto = net::kProtoVersion;
    dr.port = 47810;
    dr.name = "Host \xD0\x90";
    dr.players = 2;
    dr.max_players = 4;
    dr.info = "Space \xE2\x98\x85";
    dr.has_id = true;
    dr.host_id = 0x12345678u;
    dr.has_flags = true;
    dr.flags = net::DF_PASSWORD;
    golden_opt("protocol::DiscoverReply", dr,
               "53504352 0700 c2ba 07 486f737420d090 02 04 09 537061636520e29885 78563412 01",
               4 + 2 + 2 + 1 + dr.name.size() + 2 + 1 + dr.info.size());

    net::Hello hi;
    hi.proto = net::kProtoVersion;
    hi.build = 0xAABBCCDDu;
    hi.name = "P1-\xD0\xAF";
    hi.ext = true;
    hi.caps = net::kMyCaps;
    hi.has_token = true;
    hi.token = 0x0123456789ABCDEFull;
    hi.version = "coop 0.8.12";
    hi.has_families = true;
    hi.families = {{1, 1, 4}, {8, 1, 13}};
    hi.has_join_proof = true;
    hi.join_proof = "deadbeef";
    hi.has_resume_receipt = true;
    hi.resume_receipt = 0xFEDCBA9876543210ull;
    golden_opt("protocol::Hello(all_caps)", hi,
               "0700 ddccbbaa 05 50312dd0af df000000 efcdab8967452301 "
               "0b 636f6f7020302e382e3132 02 01 0100 0400 08 0100 0d00 "
               "08 6465616462656566 1032547698badcfe",
               2 + 4 + 1 + hi.name.size());
    hi.caps &= ~net::CAP_SEQ32;
    golden_opt("protocol::Hello(legacy)", hi,
               "0700 ddccbbaa 05 50312dd0af 5f000000 efcdab8967452301 "
               "0b 636f6f7020302e382e3132 02 01 0100 0400 08 0100 0d00 "
               "08 6465616462656566 1032547698badcfe",
               2 + 4 + 1 + hi.name.size());

    net::Welcome wel;
    wel.your_id = 1;
    wel.world = 0xCAFEBABEu;
    wel.players = {{0, "Host", "0.8.12"}, {1, "Guest-\xD0\xAF", "0.8.12"}};
    wel.ext = true;
    wel.caps = net::kMyCaps;
    wel.host_version = "0.8.12";
    wel.has_families = true;
    wel.families = {{1, 1, 4}, {8, 1, 13}};
    golden_opt("protocol::Welcome(full)", wel,
               "01 bebafeca 02 00 04 486f7374 01 08 47756573742dd0af 8d000000 "
               "06 302e382e3132 01 01 06 302e382e3132 02 01 0100 0400 08 0100 0d00",
               1 + 4 + 1 + (1 + 1 + 4) + (1 + 1 + 8));
    wel.caps &= ~net::CAP_SEQ32;
    golden_opt("protocol::Welcome(legacy)", wel,
               "01 bebafeca 02 00 04 486f7374 01 08 47756573742dd0af 0d000000 "
               "06 302e382e3132 01 01 06 302e382e3132 02 01 0100 0400 08 0100 0d00",
               1 + 4 + 1 + (1 + 1 + 4) + (1 + 1 + 8));

    golden_strict("protocol::Reject", net::Reject{net::REJ_KICKED, "Kicked \xD0\xAF"}, "05 09 4b69636b656420d0af");
    golden_opt("protocol::PlayerJoin", net::PlayerJoin{{2, "Guest-\xD0\x91", "0.8.12"}},
               "02 08 47756573742dd091 06 302e382e3132", 1 + 1 + 8);
    golden_strict("protocol::PlayerLeave", net::PlayerLeave{2, 1}, "02 01");
    golden_strict("protocol::DamageReq", net::DamageReq{0x0042u, 13.375f, -2}, "4200 00005641 feffffff");
    golden_strict("protocol::AnimEvent", net::AnimEvent{1, 0x05A5B7A1u, -1, 0x0Du}, "01 a1b7a505 ffffffff 0d");

    net::PlayerState ps;
    ps.id = 1;
    ps.time_ms = 0x00012345u;
    ps.pos = {-12.5f, 3.75f, 42.25f};
    ps.rot = {0.5f, -0.5f, 0.5f, 0.5f};
    ps.vel = {1.5f, -2.0f, 0.25f};
    ps.flags = net::PF_IN_WORLD | net::PF_MOVING | net::PF_JUMPING;
    ps.anim = 7;
    ps.health = 75.5f;
    ps.max_health = 100.0f;
    ps.species = 0x0654E276u;
    ps.mode = 0x01654C01u;
    ps.world = 0xAABBCCDDu;
    ps.scale = 1.5f;
    ps.agl = 2.5f;
    ps.body = 0.75f;
    golden_opt("protocol::PlayerState", ps,
               "01 45230100 000048c1 00007040 00002942 0000003f 000000bf 0000003f 0000003f "
               "0000c03f 000000c0 0000803e 0b 07 00009742 0000c842 76e25406 014c6501 ddccbbaa "
               "0000c03f 00002040 0000403f",
               enc(ps).size() - 12);

    net::NpcSpawn ns;
    ns.net_id = 0x0042u;
    ns.key[0] = 0x11u; ns.key[1] = 0x22u; ns.key[2] = 0x33u;
    ns.scale = 1.25f;
    ns.flags = net::NF_FAMILY | net::NF_ALPHA;
    ns.pos = {-1.5f, 2.5f, 3.75f};
    ns.rot = {0.f, 0.f, 0.f, 1.f};
    ns.health = 50.0f;
    ns.max_health = 80.0f;
    golden_strict("protocol::NpcSpawn", ns,
                  "4200 11000000 22000000 33000000 0000a03f 42 "
                  "0000c0bf 00002040 00007040 00000000 00000000 00000000 0000803f 00004842 0000a042");

    net::NpcState nst;
    nst.net_id = 0x0042u;
    nst.pos = {-1.5f, 2.5f, 3.75f};
    nst.rot = {0.5f, -0.5f, 0.5f, 0.5f};
    nst.vel = {0.25f, -0.5f, 1.0f};
    nst.health = 45.5f;
    nst.flags = net::NF_IMPRESSED | net::NF_AIR;
    golden_strict("protocol::NpcState", nst,
                  "4200 0000c0bf 00002040 00007040 0000003f 000000bf 0000003f 0000003f "
                  "0000803e 000000bf 0000803f 00003642 24");

    net::Damage dmg{2, 25.5f, -1, 0x0042u, 0x0000001Eu};
    golden_opt("protocol::Damage", dmg, "02 0000cc41 ffffffff 4200 1e000000", enc(dmg).size() - 4);

    net::Chat chat{1, "Hi \xD0\x9C\xD0\xB8\xD1\x80 \xE2\x98\x85"};
    golden_strict("protocol::Chat", chat, "01 0d00 486920d09cd0b8d18020e29885");

    net::WorldOffer wo{0x12345678u, 0x00080000u, 12u, "Planet \xD0\xAF"};
    golden_strict("protocol::WorldOffer", wo, "78563412 00000800 0c00 09 506c616e657420d0af");

    net::WorldFile wf{3u, 4096u, "Planets/home.bin"};
    golden_strict("protocol::WorldFile", wf, "0300 00100000 10 506c616e6574732f686f6d652e62696e");

    net::WorldChunk wc{3u, 1024u, {0x01, 0x23, 0x45, 0x67, 0x89, 0xAB}};
    golden_strict("protocol::WorldChunk", wc, "0300 00040000 0600 0123456789ab");
}

// ---------------------------------------------------------------- wire/cell.h (BUG-2228)
void test_wire_cell()
{
    namespace c = wire::cell;
    c::StateCell sc;
    sc.idx = 7;
    sc.inst = 0x11223344u;
    sc.model_key = {{0x01020304u, 0x05060708u, 0x090A0B0Cu}};
    sc.level = -1;
    sc.size = 1.5f;
    sc.pos = {1.0f, -2.5f, 3.75f};
    sc.vel[0] = 0.5f; sc.vel[1] = -0.5f;
    sc.rot = {0.f, 0.f, 0.f, 1.f};
    sc.hp = 80;
    sc.flags = 0x15;
    golden_strict("cell::StateCell", sc,
                  "07000000 44332211 04030201 08070605 0c0b0a09 ff 0000c03f "
                  "0000803f 000020c0 00007040 0000003f 000000bf "
                  "00000000 00000000 00000000 0000803f 50 15");

    c::StateChunk chunk;
    chunk.cycle = 0x0123u; chunk.chunk = 0; chunk.chunks = 2;
    chunk.cells = {sc};
    chunk.has_scale = true; chunk.world_scale = 2.0f;
    golden_opt("cell::StateChunk", chunk,
               "2301 00 02 01 "
               "07000000 44332211 04030201 08070605 0c0b0a09 ff 0000c03f "
               "0000803f 000020c0 00007040 0000003f 000000bf "
               "00000000 00000000 00000000 0000803f 50 15 "
               "00000040",
               5 + c::kStateCellBytes);

    golden_opt("cell::Hit", c::Hit{c::kHostHitSentinel, 20u, 1u, true, 3u}, "ffffffff 14 01 03", 6);
    golden_opt("cell::Eat", c::Eat{9u, true, 2u, 1u, 15, true, true, 0x44u},
               "09000000 02 01 0f000000 01 44000000", 4);
    golden_opt("cell::FoodHost", c::FoodHost{120, 30, true, 0x10203040u, true, 2u, true, 10, 5},
               "78000000 1e000000 40302010 02 0a000000 05000000", 8);
    golden_opt("cell::FoodGuest", c::FoodGuest{-15, false, true, 77u, true, 25},
               "f1ffffff 00 4d000000 19000000", 5);
    golden_strict("cell::Ko", c::Ko{2u, 1u, 150u, 80u}, "02 01 96 50");
    golden_strict("cell::Bitten", c::Bitten{42u}, "2a000000");

    c::MatePose mp{0xAABBCCDDu, {{1u, 2u, 3u}}, 4, 1.25f, {1.0f, 2.0f, -1.5f}, {0.25f, -0.5f}, {0.f, 0.f, 0.f, 1.f}, 1.5f};
    golden_strict("cell::MatePose", mp,
                  "00 ddccbbaa 01000000 02000000 03000000 04 0000a03f "
                  "0000803f 00000040 0000c0bf 0000803e 000000bf "
                  "00000000 00000000 00000000 0000803f 0000c03f");
    golden_strict("cell::MateGone", c::MateGone{}, "01");
    golden_strict("cell::MateCallWave", c::MateCallWave{2u}, "02 02");
    golden_strict("cell::MateInteract",
                  c::MateInteract{1u, 11u, 0x10u, 0x20u, {1.0f, 2.0f, 0.5f}, {0.f, 1.f, 0.f}, 1.5f},
                  "03 01 0b000000 10000000 20000000 0000803f 00000040 0000003f 00000000 0000803f 00000000 0000c03f");
    {
        c::MatePose bad = mp;
        bad.scale = -0.5f;
        rejects<c::MatePose>("cell::MatePose neg scale", enc(bad));
        rejects<c::MateGone>("cell::MateGone wrong kind", {0x02});
        rejects<c::MateCallWave>("cell::MateCallWave wrong kind", {0x01, 0x02});
    }
}

// ---------------------------------------------------------------- wire/civ.h (BUG-2228)
void test_wire_civ()
{
    namespace v = wire::civ;
    golden_strict("civ::WalletOp(ask)", v::WalletOp{v::K_WALLET_ASK, 0, 0.0}, "01");
    golden_strict("civ::WalletOp(set)", v::WalletOp{v::K_WALLET_SET, 42u, 1250.5}, "02 2a000000 00000000008a9340");
    golden_strict("civ::WalletOp(add)", v::WalletOp{v::K_WALLET_ADD, 43u, -300.25}, "03 2b000000 0000000000c472c0");
    golden_strict("civ::WalletOp(report)", v::WalletOp{v::K_WALLET_REPORT, 44u, 2500.0}, "04 2c000000 000000000088a340");
    golden_strict("civ::WalletTransfer", v::WalletTransfer{2u, 500.0}, "05 02 0000000000407f40");
    golden_opt("civ::Role", v::Role{3u, true, 0x0102u}, "03 0201", 1);
    rejects<v::Role>("civ::Role role>=4", {4u});
    golden_strict("civ::Alarm", v::Alarm{1u, 2u, 3u}, "01 02 03");
    golden_strict("civ::Build", v::Build{2u, 0x01020304u, {1.0f, -2.5f, 3.75f}},
                  "02 04030201 0000803f 000020c0 00007040");
    golden_strict("civ::RoadList", v::RoadList{{{0, 1, 2}, {1, 3, 1}}}, "fe 02 00 01 02 01 03 01");
    golden_strict("civ::CmdOrder", v::CmdOrder{5u, 10, 1, {2u, 7u, 0xAABBCCDDu, {1.0f, 0.5f, -0.5f}}},
                  "00 0500 0a000000 01000000 02 0700 ddccbbaa 0000803f 0000003f 000000bf");
    golden_strict("civ::CmdMove", v::CmdMove{6u, {2.0f, 0.0f, 1.5f}, 3},
                  "01 0600 00000040 00000000 0000c03f 03000000");
    golden_strict("civ::CmdBuy", v::CmdBuy{1u, 2u}, "02 01 02");
    golden_opt("civ::CmdBuild", v::CmdBuild{1u, 0x11223344u, {1.0f, 2.0f, 0.5f}, true, 1000.0f},
               "03 01 44332211 0000803f 00000040 0000003f 00007a44", 18);
    golden_strict("civ::CmdGive", v::CmdGive{0u, 2u, {11u, 12u}}, "04 00 02 02 0b00 0c00");
    golden_strict("civ::CmdSuper", v::CmdSuper{2, {1.0f, 2.0f, 3.75f}}, "05 02000000 0000803f 00000040 00007040");
    golden_strict("civ::CmdSpaceBuild",
                  v::CmdSpaceBuild{0x02000042u, 0x55667788u, {1.0f, 0.f, 0.f}, {0.f, 2.0f, 0.f}},
                  "05 42000002 88776655 0000803f 00000000 00000000 00000000 00000040 00000000");
    golden_strict("civ::CmdBuyCity", v::CmdBuyCity{3u, 1500.0f}, "06 03 0080bb44");
    golden_strict("civ::CmdCapture", v::CmdCapture{3u, 1u}, "07 03 01");
    golden_strict("civ::CmdSpecialtyAsk", v::CmdSpecialtyAsk{2u, 1}, "08 02 01000000");
    golden_strict("civ::CmdSpecialtyAnswer", v::CmdSpecialtyAnswer{2u, true, 1}, "08 02 01 01000000");
    golden_strict("civ::CmdSellVehicle", v::CmdSellVehicle{17u}, "15 1100");
    golden_strict("civ::CmdVehicleStance", v::CmdVehicleStance{17u, 2u}, "16 1100 02");
    golden_strict("civ::CmdNameAnthemCiv",
                  v::CmdNameAnthemCiv{1u, 7u, "Cap", "Emp", {1u, 2u, {60}, {0.5f}, {7}, {9u}}},
                  "18 00 01 07 03 436170 03 456d70 01000000 02000000 01 3c000000 0000003f 01 07000000 01 09000000");
    golden_strict("civ::CmdNameAnthemSpaceColony",
                  v::CmdNameAnthemSpaceColony{0x02000042u, {1.0f, 0.0f, 0.0f}, "Col"},
                  "18 01 42000002 0000803f 00000000 00000000 03 436f6c");
    golden_strict("civ::CmdNameAnthemSpaceEmpire", v::CmdNameAnthemSpaceEmpire{"Star"}, "18 02 04 53746172");
    golden_strict("civ::CmdCommSurrender", v::CmdCommSurrender{0x00112233u}, "19 33221100");

    v::StateChunk st;
    st.hdr = {9u, 0u, 1u};
    st.total_cities = 1; st.city_start = 0;
    st.cities = {{{1.0f, 0.0f, 0.0f}, 0x10u, 0u, 0.5f, 0x20u}};
    st.nodes = {{{0.0f, 2.0f, 0.0f}, 0x10u}};
    st.bld_city = 0;
    st.buildings = {{0xAAu, {1.0f, 0.5f, 0.0f}, false}};
    st.vehicles = {{3u, 0u, 0x10u, 1u, 0u, {2.0f, 0.0f, 0.0f}, {0.f, 0.f, 0.f, 1.f}, 50.0f}};
    st.has_time = true; st.time_ms = 1000u;
    st.has_tops = true; st.top_speeds = {12.5f};
    golden_opt("civ::StateChunk", st,
               "0900 00 01 01 00 01 0000803f 00000000 00000000 10000000 00 0000003f 20000000 "
               "01 00000000 00000040 00000000 10000000 "
               "00 01 aa000000 0000803f 0000003f 00000000 00 "
               "01 0300 00 10000000 01 00 00000040 00000000 00000000 00000000 00000000 00000000 0000803f 00004842 "
               "e8030000 00004841",
               enc(st).size() - 8);
    golden_strict("civ::ShotChunk",
                  v::ShotChunk{true, {{1u, 5u, {1.0f, 0.f, 0.f}, {0.f, 1.0f, 0.f}, 2u, 7u, 0x33u, {2.0f, 0.f, 0.f}, 4u, true}}},
                  "0000 fc 00 01 01 0500 0000803f 00000000 00000000 00000000 0000803f 00000000 "
                  "02 0700 33000000 00000040 00000000 00000000 04 01");
    golden_opt("civ::BuildingHpChunk",
               v::BuildingHpChunk{2u, {{0x44u, {1.0f, 0.f, 0.f}, 75.5f}}, true, {{0, 0, 0, 32767}}},
               "0000 fd 00 02 01 44000000 0000803f 00000000 00000000 00009742 524f5431 0000 0000 0000 ff7f",
               6 + 20);
    golden_opt("civ::TurretChunk",
               v::TurretChunk{1u, {{1.0f, 0.f, 0.f}}, true, {100.0f}, {0u}},
               "0000 fb 00 01 01 0000803f 00000000 00000000 01 0000c842 00",
               6 + 12);
    golden_strict("civ::TribeChunk", v::TribeChunk{{{1.0f, 2.0f, 0.f}}}, "0000 fa 00 01 0000803f 00000040 00000000");
    golden_strict("civ::InfluenceChunk",
                  v::InfluenceChunk{{{0u, 0x10u, {{0x10u, 5}}, 0.5f, 0x20u, {{0x20u, 1000.0f}}}}},
                  "0000 f9 00 01 00 10000000 01 10000000 05000000 0000003f 20000000 01 20000000 00007a44");
    golden_strict("civ::VehKinChunk",
                  v::VehKinChunk{12u, 500u, {{3u, {1.0f, 0.f, 0.f}, {0.f, 0.f, 0.f, 1.f}, {0.5f, 0.f, 0.f}, 10.0f}}},
                  "0c00 f8 00 f4010000 01 0300 0000803f 00000000 00000000 "
                  "00000000 00000000 00000000 0000803f 0000003f 00000000 00000000 00002041");
    golden_strict("civ::SwFxChunk", v::SwFxChunk{1u, 3u, {1.0f, 0.5f, 0.f}}, "0000 f7 00 01 03 0000803f 0000003f 00000000");
    golden_strict("civ::OrnamentChunk", v::OrnamentChunk{2u, 0x55u, {{0x66u, {1.0f, 0.f, 0.f}}}},
                  "0000 f6 00 02 55000000 01 66000000 0000803f 00000000 00000000");
    golden_strict("civ::NameAnthemChunk", v::NameAnthemChunk{0u, 0x10u, "A", "B", false, {}},
                  "0000 f5 00 00 10000000 01 41 01 42 00");
    golden_strict("civ::SpecialtyChunk", v::SpecialtyChunk{{0u, 1u, 2u}}, "0000 f4 00 03 00 01 02");
    v::NodeCaptureRow ncr;
    ncr.node_idx = 1u; ncr.pos = {1.0f, 0.f, 0.f};
    ncr.claiming_active = 1u; ncr.claiming_pol = 0x10u; ncr.claiming_veh_id = 7u; ncr.elapsed_ms = 2500u;
    ncr.hostile_pol[0] = 0x20u; ncr.hostile_prog[0] = 0.5f;
    golden_strict("civ::NodeCaptureChunk", v::NodeCaptureChunk{{ncr}},
                  "0000 f3 00 01 01 0000803f 00000000 00000000 01 10000000 0700 c409 "
                  "20000000 0000003f ffffffff 00000000 ffffffff 00000000");
    golden_strict("civ::VehRosterChunk", v::VehRosterChunk{{{3u, 0x05u}, {4u, 0x82u}}}, "0000 f2 00 02 0300 05 0400 82");
    golden_strict("civ::TradeCashVfxChunk", v::TradeCashVfxChunk{{1.0f, 2.0f, 0.f}, 0x10u, 0x20u},
                  "0000 f1 00 0000803f 00000040 00000000 10000000 20000000");
}

void test_wsync_golden()
{
    wsync::Entry e;
    e.key = 1u;
    e.v[0] = 20u;
    e.v[1] = 100u;
    wsync::Packet leg;
    leg.kind = 0;
    leg.mode = 0x1654C00u;
    leg.rows.push_back({6u, 2u, {e}});
    golden_strict("wsync::Packet(legacy)", leg,
                  "00 004c6501 01 06 02 01 01000000 14000000 64000000");

    wsync::Packet revp = leg;
    revp.has_rev = true;
    revp.world_gen = 2u;
    revp.rev = 7u;
    golden_opt("wsync::Packet(rev)", revp,
               "00 004c6501 01 06 02 01 01000000 14000000 64000000 5357 01 01 02000000 07000000",
               21);

    wsync::Entry me;
    me.key = 13u;
    me.v[0] = 1u; me.v[1] = 2u; me.v[2] = 3u;
    me.v[3] = 4u; me.v[4] = 5u; me.v[5] = 6u;
    wsync::Packet mp;
    mp.kind = 0;
    mp.mode = 0x1654C02u;
    mp.rows.push_back({wsync::kRowMarkerPage, 6u, {me}});
    mp.has_rev = true;
    mp.world_gen = 1u;
    mp.rev = 3u;
    mp.has_marker_page = true;
    mp.marker_page = {5u, 1u, 2u};
    golden_opt("wsync::Packet(marker_page)", mp,
               "00 024c6501 01 14 06 01 "
               "0d000000 01000000 02000000 03000000 04000000 05000000 06000000 "
               "5357 01 03 01000000 03000000 05000000 0100 0200",
               37);
}

void test_vote_golden()
{
    coop_core::VoteMsg leg;
    leg.active = true;
    leg.left = 60;
    leg.text = "Go";
    leg.has_editor = true;
    leg.editor = 0u;
    leg.has_flags = true;
    leg.flags = 2u;
    leg.has_round = true;
    leg.round = 1u;
    leg.has_next_stage = false;
    golden_opt("coop_core::VoteMsg(legacy_0815)", leg,
               "01 3c 02 476f 00000000 02 01000000", 5);

    coop_core::VoteMsg ext = leg;
    ext.flags = 10u;
    ext.round = 2u;
    ext.has_next_stage = true;
    ext.next_stage = (uint8_t)rivals::Stage::Creature;
    golden_opt("coop_core::VoteMsg(next_stage)", ext,
               "01 3c 02 476f 00000000 0a 02000000 01", 5);
}

void test_wire_mods_v11()
{
    namespace wm = wire::mods;

    wm::WorldObjectPayload wo;
    wo.op = wm::OBJ_OP_SPAWN;
    wo.owner_peer = 1u;
    wo.flags = 0xABCD1234u;
    wo.object_id = 0x0123456789ABCDEFull;
    wo.planet_id = 0x40001234u;
    wo.type_id = 0x11223344u;
    wo.model_instance = 0x55667788u;
    wo.model_type = 0x2B978C46u;
    wo.model_group = 0x40626200u;
    wo.pos[0] = 1.0f;
    wo.pos[1] = -2.5f;
    wo.pos[2] = 3.75f;
    wo.rot[0] = 0.f;
    wo.rot[1] = 0.f;
    wo.rot[2] = 0.f;
    wo.rot[3] = 1.f;
    wo.scale = 1.5f;
    wo.revision = 7u;
    wo.custom_data = {'v', '1', '1'};
    golden_strict("mods::WorldObjectPayload", wo,
                  "00 01 3412cdab efcdab8967452301 34120040 44332211 88776655 468c972b 00626240 "
                  "0000803f 000020c0 00007040 00000000 00000000 00000000 0000803f 0000c03f 07000000 0300 763131");

    wm::PuppetExtPayload pe;
    pe.player_id = 2u;
    pe.pose_flags = 5u;
    pe.extra[0] = 1.25f;
    pe.extra[1] = -2.5f;
    pe.extra[2] = 3.75f;
    pe.state_id = 9u;
    pe.custom = {0xAAu, 0x55u};
    golden_strict("mods::PuppetExtPayload", pe,
                  "02 05000000 0000a03f 000020c0 00007040 09000000 02 aa55");

    wm::CreationSidecarPayload cs;
    cs.creation_instance = 0x7F550001u;
    cs.creation_type = 0x2B978C46u;
    cs.creation_group = 0x40626200u;
    cs.blob_hash64 = 0x1122334455667788ull;
    cs.blob_size = 1024u;
    cs.revision = 2u;
    cs.flags = wm::SIDECAR_FLAG_HAS_BLOB;
    cs.mime_or_tag = "v1";
    cs.metadata = {'o', 'k'};
    golden_strict("mods::CreationSidecarPayload", cs,
                  "0100557f 468c972b 00626240 8877665544332211 00040000 02000000 02 02 7631 0200 6f6b");

    wm::ModBlobMsg bm;
    bm.subkind = wm::BLOB_CHUNK;
    bm.flags = wm::BF_NONE;
    bm.sender_peer = 0u;
    bm.target_peer = 1u;
    bm.mod_id_hash = 0x12345678u;
    bm.blob_hash64 = 0x0102030405060708ull;
    bm.total_size = 4u;
    bm.chunk_index = 0u;
    bm.chunk_count = 1u;
    bm.payload = {0xDEu, 0xADu, 0xBEu, 0xEFu};
    golden_strict("mods::ModBlobMsg(CHUNK)", bm,
                  "02 00 00 01 78563412 0807060504030201 04000000 0000 0100 0400 deadbeef");
}

} // namespace

int main()
{
    test_wire_common();
    test_wire_mods_v11();
    test_wire_adv_editor();
    test_wire_adventure();
    test_wire_cell();
    test_wire_civ();
    test_wire_history();
    test_wire_rivals();
    test_wire_rivals_faction();
    test_wire_space_allies_and_cities();
    test_wire_shared_res();
    test_wire_creature_social();
    test_wire_tribe_anim();
    test_wire_tribe_cmd();
    test_wire_space_badges();
    test_wire_space_contracts();
    test_wire_space_core();
    test_wire_space_diplomacy();
    test_wire_space_eco();
    test_wire_space_finale();
    test_wire_space_map();
    test_wire_space_planets();
    test_wire_space_rivalry();
    test_wire_space_trade();
    test_wire_space_ufo();
    test_net_lobby();
    test_net_sreport();
    test_fields_wire();
    test_dna();
    test_net_protocol();
    test_wsync_golden();
    test_vote_golden();

    if (g_fail) {
        printf("wire_golden_tests: FAILED (%d failures, %d golden vectors, %d checks)\n", g_fail, g_golden, g_checks);
        return 1;
    }
    printf("wire_golden_tests: %d golden vectors, %d checks passed\n", g_golden, g_checks);
    return 0;
}
