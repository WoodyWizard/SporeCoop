// Native tests for the species line's portable part (species_line_core.h, WP-0 of docs/plan-0.7.16.md, BUG-1270): the
// rules of each stage, what the host sends of a row, the wire / store format and the store record.
// make test (built with AddressSanitizer).
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <set>
#include <string>
#include <vector>

#define CREATIONS_PORTABLE_ONLY
#include "creations.h"
#define OWN_CAPTAIN_PORTABLE_ONLY
#include "own_captain.h"
#define PARTS_PORTABLE_ONLY
#include "parts.h"
#define WOBJ_PORTABLE_ONLY
#include "worldobj.h"
#include "lifecycle.h"
#include "model_paint.h"
#include "net/buffer.h"
#include "player_store.h"
#include "species_line_core.h"
#include "world_name.h"

static int g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            printf("  FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);        \
            g_fail++;                                                    \
        }                                                                \
    } while (0)

using namespace species;

constexpr uint32_t kCrt = 0x2B978C46, kCrtG = 0x40626200, kVeh = 0x24682294, kVehG = 0x40646200;

static auto all = [](Source) { return true; };

static void test_picker_name()
{
    const std::vector<creations::Option> options = {
        {{44, kCrt, kCrtG}, "Swoop"},
        {{40, kCrt, kCrtG}, "Puff"},
        {{39, kCrt, kCrtG}, "Swoop"},
        {{38, kCrt, kCrtG}, "Swoop"},
    };
    using creations::picker_name;
    CHECK(picker_name(options[0], options) == "[3/3] Swoop");
    CHECK(picker_name(options[1], options) == "Puff");
    CHECK(picker_name(options[2], options) == "[2/3] Swoop");
    CHECK(picker_name(options[3], options) == "[1/3] Swoop");
    CHECK(picker_name({options[0].key, "", true}, options).empty());
    CHECK(picker_name({{32, kCrt, kCrtG}, "Swoop"}, options) == "Swoop");
    CHECK(options[0].name == "Swoop");
}

static void test_rules()
{
    printf("rules\n");
    Row r;
    // nothing made: every stage the world's own
    for (int s = 0; s < (int)Stage::Count; s++)
        CHECK(pick(r, (Stage)s, all) == Source::None);
    // an own creature: Creature, Tribe and Civ are the creature; Cell is never the Row's (creations keeps the cell)
    r.creature = 0x1111;
    CHECK(pick(r, Stage::Cell, all) == Source::None);
    CHECK(pick(r, Stage::Creature, all) == Source::Creature);
    CHECK(pick(r, Stage::Tribe, all) == Source::Creature);
    CHECK(pick(r, Stage::Civ, all) == Source::Creature);
    // a tribe outfit made for this creature: Tribe and Civ wear it
    r.tribe = tribe_ref(r, 0x2222, kCrt, kCrtG, shared_instance(0xABCDEF));
    CHECK(r.tribe.made_for == 0x1111);
    CHECK(tribe_counts(r) && tribe_line_own(r) == 0x2222);
    CHECK(pick(r, Stage::Creature, all) == Source::Creature);
    CHECK(pick(r, Stage::Tribe, all) == Source::Tribe);
    CHECK(pick(r, Stage::Civ, all) == Source::Tribe);
    // a Civ outfit made for that tribe line: Civ wears it, Tribe still the tribe outfit
    r.civ = civ_ref(r, 0x3333, kCrt, kCrtG, shared_instance(0x123456));
    CHECK(r.civ.made_for == 0x2222);
    CHECK(pick(r, Stage::Tribe, all) == Source::Tribe);
    CHECK(pick(r, Stage::Civ, all) == Source::Civ);
    // another creature: the tribe outfit was not made for it, the Civ outfit not for its tribe line
    Row o = r;
    o.creature = 0x4444;
    CHECK(!tribe_counts(o) && tribe_line_own(o) == 0x4444 && !civ_counts(o));
    CHECK(pick(o, Stage::Tribe, all) == Source::Creature);
    CHECK(pick(o, Stage::Civ, all) == Source::Creature);
    // back to the first creature: both outfits count again (they are kept)
    o.creature = 0x1111;
    CHECK(pick(o, Stage::Civ, all) == Source::Civ);
    // a Civ outfit made for the creature (no tribe outfit then) counts while the tribe line is the creature
    Row c;
    c.creature = 0x1111;
    c.civ = civ_ref(c, 0x5555, kCrt, kCrtG, shared_instance(7));
    CHECK(c.civ.made_for == 0x1111 && pick(c, Stage::Civ, all) == Source::Civ);
    c.tribe = tribe_ref(c, 0x2222, kCrt, kCrtG, shared_instance(8)); // a tribe outfit made later: a new tribe line
    CHECK(pick(c, Stage::Civ, all) == Source::Tribe);
    // the world's own creature (0): an outfit made for it counts
    Row w;
    w.tribe = tribe_ref(w, 0x2222, kCrt, kCrtG, shared_instance(9));
    CHECK(w.tribe.made_for == 0 && pick(w, Stage::Tribe, all) == Source::Tribe);
    CHECK(pick(w, Stage::Creature, all) == Source::None);
    // an outfit not sent yet (no shared key) does not count
    Row u = r;
    u.tribe.shared = 0;
    CHECK(pick(u, Stage::Tribe, all) == Source::Creature);
    CHECK(!civ_counts(u) || u.civ.made_for == tribe_line_own(u));
    // a source this game cannot use falls back: Civ -> Tribe -> Creature -> None
    CHECK(pick(r, Stage::Civ, [](Source s) { return s != Source::Civ; }) == Source::Tribe);
    CHECK(pick(r, Stage::Civ, [](Source s) { return s == Source::Creature; }) == Source::Creature);
    CHECK(pick(r, Stage::Tribe, [](Source s) { return s != Source::Tribe; }) == Source::Creature);
    CHECK(pick(r, Stage::Civ, [](Source) { return false; }) == Source::None);
}

static void test_creations()
{
    printf("cell and creature from creations\n");
    CHECK(is_copy(0x7C123456) && !is_copy(0x7C000000) && !is_copy(0x7B123456) && !is_copy(0xBAF1AD40));
    // the shared copy of a player's own creation counts in both stages
    CHECK(creation_counts(Stage::Creature, 0x7C123456, true, false));
    CHECK(creation_counts(Stage::Cell, 0x7C123456, true, false));
    // a key without records (a premade, the world's own): the cell counts unless it is the host's, the creature never
    CHECK(creation_counts(Stage::Cell, 0xBAF1AD40, true, false));
    CHECK(!creation_counts(Stage::Cell, 0xBAF1AD40, true, true));
    CHECK(!creation_counts(Stage::Creature, 0x0612AB34, true, false));
    // unknown here (its records are on their way, BUG-0455), none, or the host's: never
    CHECK(!creation_counts(Stage::Cell, 0x7C123456, false, false));
    CHECK(!creation_counts(Stage::Creature, 0x7C123456, false, false));
    CHECK(!creation_counts(Stage::Cell, 0, true, false));
    CHECK(!creation_counts(Stage::Creature, 0x7C123456, true, true));
}

static void test_shared()
{
    printf("shared keys\n");
    CHECK(shared_instance(0xFFABCDEF) == 0x7BABCDEF);
    CHECK(is_shared(0x7B000001) && !is_shared(0x7B000000) && !is_shared(0x7C123456) && !is_shared(0x2222));
    Row r;
    r.creature = 1;
    r.tribe = tribe_ref(r, 2, kCrt, kCrtG, 0x7B000002);
    r.civ = civ_ref(r, 3, kCrt, kCrtG, 0x7B000003);
    r.designs[0x99E92F05] = {4, kVeh, kVehG, 0x7B000004, 0};
    std::set<uint32_t> host_has{0x7B000002, 0x7B000004};
    Row s = resolved(r, [&](uint32_t i) { return host_has.count(i) != 0; });
    CHECK(s.tribe.shared == 0x7B000002 && s.civ.shared == 0 && s.designs[0x99E92F05].shared == 0x7B000004);
    CHECK(s.civ.own == 3 && s.civ.made_for == 2); // the owner's side stays
    CHECK(pick(s, Stage::Civ, all) == Source::Tribe); // the Civ outfit counts nowhere until its records are there
}

static void test_format()
{
    printf("format\n");
    Row r;
    CHECK(r.empty());
    Row e;
    CHECK(decode(encode(r), e) && e == r && e.empty());
    r.creature = 0x11223344;
    r.tribe = tribe_ref(r, 0x55667788, kCrt, kCrtG, 0x7B0000AA);
    r.civ = civ_ref(r, 0x99AABBCC, kCrt, kCrtG, 0);
    r.designs[0x99E92F05] = {0x1234, 0x2399BE55, 0x40636200, 0x7B0000BB, 0};
    r.designs[0x4E3F7777] = {0x5678, kVeh, kVehG, 0, 0};
    std::vector<uint8_t> d = encode(r);
    CHECK(d.size() == 1 + 4 + 20 + 20 + 1 + 2 * 24);
    CHECK(d[0] == kRowVersion && d[1] == 0x44 && d[4] == 0x11); // little endian
    Row b;
    CHECK(decode(d, b) && b == r);
    // a newer version's trailing bytes are ignored
    std::vector<uint8_t> longer = d;
    longer.push_back(0xEE);
    CHECK(decode(longer, b) && b == r);
    // cut anywhere: no row
    for (size_t n = 0; n < d.size(); n++) {
        std::vector<uint8_t> cut(d.begin(), d.begin() + n);
        Row x;
        x.creature = 9;
        CHECK(!decode(cut, x) && x.empty());
    }
    // another version
    std::vector<uint8_t> v2 = d;
    v2[0] = 2;
    CHECK(!decode(v2, b));
    // a shared key that is not ours, a ref without a type, a design without a key: refused
    Row bad = r;
    bad.tribe.shared = 0x12345678;
    CHECK(!decode(encode(bad), b));
    bad = r;
    bad.civ.type = 0;
    CHECK(!decode(encode(bad), b));
    bad = r;
    bad.designs[0x0FF10521] = {};
    CHECK(!decode(encode(bad), b));
    bad = r;
    bad.tribe = {};
    bad.tribe.made_for = 5; // nothing made, yet "made for"
    CHECK(!decode(encode(bad), b));
    // a duplicate design id on the wire (encode never writes one)
    std::vector<uint8_t> dup = d;
    dup[45] = 3; // n = 3
    dup.insert(dup.end(), d.end() - 24, d.end());
    CHECK(!decode(dup, b));
    // more designs than the limit: the first kMaxDesigns go out
    Row many;
    for (uint32_t i = 1; i <= kMaxDesigns + 5; i++)
        many.designs[i] = {i, kVeh, kVehG, 0, 0};
    CHECK(decode(encode(many), b) && b.designs.size() == kMaxDesigns && b.designs.begin()->first == 1);
}

static void test_store()
{
    printf("store record\n");
    pstore::Store s;
    s.reset("game3/madas.spo");
    std::string bob = pstore::stable_key(7, "t:1");
    Row r;
    r.creature = 0x1111;
    r.tribe = tribe_ref(r, 0x2222, kCrt, kCrtG, shared_instance(0xABCDEF));
    r.designs[0x4E3F7777] = {0x3333, kVeh, kVehG, shared_instance(0x10), 0};
    CHECK(s.put(bob, "Bob", kStoreFeature, kStoreVersion, encode(r), 100));
    CHECK(!s.put(bob, "Bob", kStoreFeature, kStoreVersion, encode(r), 100)); // the same: no change
    // through the file's text and back
    pstore::Store t;
    CHECK(t.parse(s.text(), "game3/madas.spo") == pstore::Parsed::Ok);
    const pstore::Record* rec = t.get(bob, kStoreFeature);
    Row back;
    CHECK(rec && rec->ver == kStoreVersion && decode(rec->data, back) && back == r);
    // an empty row removes the record (a player with nothing kept is not written)
    CHECK(t.put(bob, "Bob", kStoreFeature, kStoreVersion, {}, 200, true));
    CHECK(!t.get(bob, kStoreFeature) && t.players.empty());
}

static void test_creature_starter_filtering()
{
    printf("creature starter filtering (BUG-1583)\n");
    Row r;
    r.creature = 0x1111;
    r.tribe = tribe_ref(r, 0x2222, kCrt, kCrtG, shared_instance(0xAA));
    r.civ = civ_ref(r, 0x3333, kCrt, kCrtG, shared_instance(0xBB));
    CHECK(!is_row_outfit_instance(r, 0x1111));
    CHECK(is_row_outfit_instance(r, 0x2222));
    CHECK(is_row_outfit_instance(r, 0x3333));

    // Stream repro (BUG-1583): Civ-armored creature with 24 HP and Strike lvl 5 MUST be rejected at brain 0
    CreatureStageStats civ_armored{0x7C8C857E, 14.0f, 24.0f, 5.0f, false, false};
    CHECK(is_overpowered_or_outfitted_starter(civ_armored, 10.0f));

    // Known outfit or outfitter-part creature MUST be rejected even with low HP
    CreatureStageStats tribe_outfit{0x2222, 0.0f, 10.0f, 1.0f, true, false};
    CreatureStageStats civ_hat{0x4444, 2.0f, 12.0f, 1.0f, false, true};
    CHECK(is_overpowered_or_outfitted_starter(tribe_outfit, 10.0f));
    CHECK(is_overpowered_or_outfitted_starter(civ_hat, 10.0f));

    // High-combat-level creature (Strike lvl 4) rejected even if HP is moderate
    CreatureStageStats high_combat{0x5555, 2.0f, 12.0f, 4.0f, false, false};
    CHECK(is_overpowered_or_outfitted_starter(high_combat, 10.0f));

    // Clean starting Creature-stage creature (10-12 HP, Strike lvl 1-2) is accepted
    CreatureStageStats clean_starter{0x6666, 2.0f, 12.0f, 2.0f, false, false};
    CHECK(!is_overpowered_or_outfitted_starter(clean_starter, 10.0f));

    // Auto-selector skips Civ-armored & outfitted entries and picks clean starter
    std::vector<CreatureStageStats> mixed = {civ_armored, tribe_outfit, high_combat, clean_starter};
    CHECK(select_clean_creature_starter(mixed, 10.0f) == 0x6666);

    // When only Civ/outfitted creatures exist, returns 0 (clean fallback to Host's starting Creature species)
    std::vector<CreatureStageStats> only_civ = {civ_armored, tribe_outfit, civ_hat};
    CHECK(select_clean_creature_starter(only_civ, 10.0f) == 0);
}

static void test_store_reoffer_guard()
{
    printf("store re-offer preservation across world open (BUG-1793 GAW-17)\n");
    pstore::Store s;
    s.reset("game1/alpha.spo");
    std::string alice = pstore::stable_key(9, "t:alice");
    Row saved;
    saved.creature = 0x1111;
    saved.tribe = tribe_ref(saved, 0x2222, kCrt, kCrtG, shared_instance(0xCC));
    saved.designs[0x4E3F7777] = {0x3333, kVeh, kVehG, shared_instance(0xDD), 0};
    CHECK(s.put(alice, "Alice", kStoreFeature, kStoreVersion, encode(saved), 100));

    // Simulate Host opening save after menu-time empty offer: until re-offered, existing store entry must stay intact
    std::set<uint8_t> offered; // cleared on store::serial() change
    Row empty_menu_row;
    empty_menu_row.creature = 0x1111;
    if (offered.count(1) || !s.get(alice, kStoreFeature))
        s.put(alice, "Alice", kStoreFeature, kStoreVersion, encode(empty_menu_row), 200, true);
    const pstore::Record* rec = s.get(alice, kStoreFeature);
    Row got;
    CHECK(rec && rec->ver == kStoreVersion && decode(rec->data, got) && got == saved);

    // Once offered and guest updates its row, saving updates the store normally
    offered.insert(1);
    Row updated = saved;
    updated.civ = civ_ref(updated, 0x4444, kCrt, kCrtG, shared_instance(0xEE));
    if (offered.count(1) || !s.get(alice, kStoreFeature))
        CHECK(s.put(alice, "Alice", kStoreFeature, kStoreVersion, encode(updated), 300, true));
    rec = s.get(alice, kStoreFeature);
    CHECK(rec && decode(rec->data, got) && got == updated);
}

static void test_session_reg_cache_reset()
{
    printf("session reg cache reset across sessions (Bug #5)\n");
    struct TestKey {
        uint32_t instance = 0, type = 0, group = 0;
        bool operator==(const TestKey&) const = default;
    };
    // Model creations::on_session_end() dropping g_line_pkgs while RegCache tracks registered 0x7B...... keys
    std::set<uint32_t> loaded_line_pkgs;
    auto key_known = [&](const TestKey& k) { return k.instance != 0 && loaded_line_pkgs.count(k.instance) != 0; };

    RegCache<TestKey> cache;
    const uint32_t shared_outfit = shared_instance(0xCAFE01u);
    const TestKey reg_key{shared_outfit, kCrt, kCrtG};

    // Session 1: bundle arrives, needs registration, gets registered
    CHECK(cache.needs_register(shared_outfit));
    loaded_line_pkgs.insert(shared_outfit);
    cache.record(shared_outfit, reg_key);
    CHECK(!cache.needs_register(shared_outfit));
    CHECK(cache.lookup(shared_outfit, key_known) == reg_key);
    CHECK(cache.size() == 1u);

    // Duplicate bundle inside same session is skipped
    CHECK(!should_register_shared_bundle(true, false));
    CHECK(!should_register_shared_bundle(false, true));
    CHECK(should_register_shared_bundle(false, false));

    // Session end: creations::on_session_end() drops g_line_pkgs AND species::session_reset() clears g_reg
    loaded_line_pkgs.clear();
    // Without cache.clear(), lookup() fails because package is gone while needs_register() would return false!
    CHECK(cache.lookup(shared_outfit, key_known).instance == 0);
    cache.clear();
    CHECK(cache.size() == 0u);

    // Session 2: same 0x7B...... bundle arrives again -> MUST re-register and resolve cleanly
    CHECK(cache.needs_register(shared_outfit));
    loaded_line_pkgs.insert(shared_outfit);
    cache.record(shared_outfit, reg_key);
    CHECK(!cache.needs_register(shared_outfit));
    CHECK(cache.lookup(shared_outfit, key_known) == reg_key);

    // Verify Row resolution works again in Session 2
    Row r;
    r.creature = 0x1111u;
    r.tribe = tribe_ref(r, 0x2222u, kCrt, kCrtG, shared_outfit);
    Row res = resolved(r, [&](uint32_t sh) { return cache.lookup(sh, key_known).instance != 0; });
    CHECK(res.tribe.shared == shared_outfit);
    CHECK(pick(res, Stage::Tribe, [&](Source s) {
              return s == Source::Tribe && cache.lookup(res.tribe.shared, key_known).instance != 0;
          }) == Source::Tribe);

    // Refused bundle in Session 1 is also cleared on session reset so Session 2 (with unlocked parts) retries
    const uint32_t shared_missing = shared_instance(0xBEEF02u);
    CHECK(cache.needs_register(shared_missing));
    cache.record(shared_missing, TestKey{});
    CHECK(!cache.needs_register(shared_missing));
    cache.clear();
    CHECK(cache.size() == 0u);
    CHECK(cache.needs_register(shared_missing));
}

static void test_ephemeral_keys_and_dbpf_retire_fence()
{
    printf("ephemeral keys, outfit group, and DBPF retirement fence (pass2)\n");
    CHECK(creations::kOutfitPartGroup == 0x40686000u);
    CHECK(creations::is_ephemeral_instance(0x7A000001u));
    CHECK(creations::is_ephemeral_instance(0x7B123456u));
    CHECK(creations::is_ephemeral_instance(0x7CABCDEFu));
    CHECK(creations::is_ephemeral_instance(0x7D999999u));
    CHECK(!creations::is_ephemeral_instance(0u));
    CHECK(!creations::is_ephemeral_instance(0x06543210u));
    CHECK(!creations::is_ephemeral_instance(0x79FFFFFFu));
    CHECK(!creations::is_ephemeral_instance(0x7E000000u));

    // DBPF retirement fence: never Close/Release mid-stage, while baker busy, held, refcount != 1, or before grace
    CHECK(!creations::dbpf_retire_fence_ready(false, false, false, 1, 10.0));
    CHECK(!creations::dbpf_retire_fence_ready(true, true, false, 1, 10.0));
    CHECK(!creations::dbpf_retire_fence_ready(true, false, true, 1, 10.0));
    CHECK(!creations::dbpf_retire_fence_ready(true, false, false, 2, 10.0));
    CHECK(!creations::dbpf_retire_fence_ready(true, false, false, 0, 10.0));
    CHECK(!creations::dbpf_retire_fence_ready(true, false, false, 1, 4.9));
    CHECK(creations::dbpf_retire_fence_ready(true, false, false, 1, 5.0));
    CHECK(creations::dbpf_retire_fence_ready(true, false, false, 1, 12.0));
}

static void test_own_captain_restore_rules()
{
    printf("own_captain save/session-end restore rules (pass2 #303 #1)\n");
    uint32_t out = 0;
    // Space Together: restore world orig when mine is active (non-ephemeral or ephemeral)
    CHECK(own_captain::should_restore_captain_on_save_or_end(false, false, 0x06111111u, 0x06111111u, 0x06999999u,
                                                             0x06111111u, out));
    CHECK(out == 0x06999999u);
    CHECK(own_captain::should_restore_captain_on_save_or_end(false, false, 0x7B123456u, 0x7B123456u, 0x06999999u,
                                                             0x06222222u, out));
    CHECK(out == 0x06999999u);
    // Space Together with ephemeral key when orig is unknown/ephemeral falls back to real_own
    CHECK(own_captain::should_restore_captain_on_save_or_end(false, false, 0x7C123456u, 0x7C123456u, 0x7D000001u,
                                                             0x06222222u, out));
    CHECK(out == 0x06222222u);

    // Unified Space Rivals: keep non-ephemeral own captain across saves/session end
    CHECK(!own_captain::should_restore_captain_on_save_or_end(true, false, 0x06222222u, 0x06222222u, 0x06999999u,
                                                              0x06222222u, out));
    // Unified Space Rivals: ALWAYS restore ephemeral 0x7B/0x7C/0x7D captain back to real_own before unmount/save!
    CHECK(own_captain::should_restore_captain_on_save_or_end(true, false, 0x7B555555u, 0x7B555555u, 0x06999999u,
                                                             0x06222222u, out));
    CHECK(out == 0x06222222u);
    CHECK(own_captain::should_restore_captain_on_save_or_end(true, false, 0x7C555555u, 0x7C555555u, 0x06999999u,
                                                             0u, out));
    CHECK(out == 0x06999999u);

    // Separate own Space save: never touch real captain, still unshadow stray ephemeral key
    CHECK(!own_captain::should_restore_captain_on_save_or_end(false, true, 0x06222222u, 0x06222222u, 0x06999999u,
                                                              0x06222222u, out));
    CHECK(own_captain::should_restore_captain_on_save_or_end(false, true, 0x7B555555u, 0x7B555555u, 0x06999999u,
                                                             0x06222222u, out));
    CHECK(out == 0x06222222u);
}

static void test_cell_creature_twins_and_wobj_helpers()
{
    printf("Cell->Creature twin parts, DNA carryover, city_ornament cap, fruit_make slots (pass2)\n");
    std::vector<parts::Key> unl, lck;
    parts::partition_cell_creature_twins(0u, unl, lck);
    CHECK(unl.empty() && lck.size() == 12u);

    // Eyes slot 11 unlocks all 3 eye twins; Jaw slot 2 unlocks Jaw twin
    parts::partition_cell_creature_twins((1u << 11) | (1u << 2), unl, lck);
    CHECK(unl.size() == 4u && lck.size() == 8u);
    for (const auto& k : unl)
        CHECK(k.second == parts::kCreaturePartGroup);

    // Full Cell parts mask (bits 2..11) unlocks all 12 twins
    uint32_t all_cell = 0;
    for (int s = 2; s <= 11; ++s)
        all_cell |= (1u << s);
    parts::partition_cell_creature_twins(all_cell, unl, lck);
    CHECK(unl.size() == 12u && lck.empty());

    // Cell leftover DNA carryover
    CHECK(parts::cell_carryover_dna(0) == 50);
    CHECK(parts::cell_carryover_dna(-25) == 50);
    CHECK(parts::cell_carryover_dna(75) == 125);

    // Non-Rivals Cell->Creature DNA carryover policy (allows both lowering and raising DNA, skips Cell Rivals)
    float dna_out = 0.f;
    CHECK(!parts::should_apply_cell_carryover_dna(true, true, 0, 150.f, 75, dna_out));
    CHECK(!parts::should_apply_cell_carryover_dna(false, false, 0, 150.f, 75, dna_out));
    CHECK(!parts::should_apply_cell_carryover_dna(false, true, 1, 150.f, 75, dna_out));
    CHECK(parts::should_apply_cell_carryover_dna(false, true, 0, 150.f, 75, dna_out) && dna_out == 75.f);
    CHECK(parts::should_apply_cell_carryover_dna(false, true, 0, 50.f, 125, dna_out) && dna_out == 125.f);
    CHECK(!parts::should_apply_cell_carryover_dna(false, true, 0, 100.2f, 100, dna_out));
    CHECK(parts::should_apply_cell_carryover_dna(false, true, 0, 100.f, 999, dna_out) && dna_out == 500.f);
    CHECK(parts::should_apply_cell_carryover_dna(false, true, 0, 100.f, 10, dna_out) && dna_out == 50.f);

    // city_ornament 60 m relocate cap
    CHECK(wobj::city_ornament_relocate_ok(0.f));
    CHECK(wobj::city_ornament_relocate_ok(60.f));
    CHECK(!wobj::city_ornament_relocate_ok(60.1f));
    CHECK(!wobj::city_ornament_relocate_ok(2500.f));
    CHECK(!wobj::city_ornament_relocate_ok(-1.f));
    CHECK(!wobj::city_ornament_relocate_ok(NAN));

    // fruit_make slot picker: prefer empty slot (no regrow); fallback to slot 0 + regrow when full
    bool regrow = true;
    CHECK(wobj::pick_fruit_drop_slot(0b0101u, 0b1111u, regrow) == 1 && !regrow);
    CHECK(wobj::pick_fruit_drop_slot(0b0000u, 0b1111u, regrow) == 0 && !regrow);
    CHECK(wobj::pick_fruit_drop_slot(0b1111u, 0b1111u, regrow) == 0 && regrow);
    CHECK(wobj::pick_fruit_drop_slot(0b0001u, 0u, regrow) == 0 && regrow);

    // CORE-07: ephemeral->orig ownership & save-key delegation for 0x7B vehicles/buildings and 0x7C line creatures
    CHECK(creations::is_local_or_host_owner(0, 1, true));
    CHECK(creations::is_local_or_host_owner(1, 1, true));
    CHECK(!creations::is_local_or_host_owner(2, 1, true));
    CHECK(!creations::is_local_or_host_owner(1, 0, true));
    CHECK(creations::is_local_or_host_owner(0, 0, false));
    CHECK(!creations::is_local_or_host_owner(1, 1, false));
    CHECK(creations::should_delegate_save_key_to_line(0x7B000001u, 0x2B978C46u, true));  // 0x7B creature
    CHECK(creations::should_delegate_save_key_to_line(0x7B000002u, 0x24682294u, true));  // 0x7B vehicle
    CHECK(creations::should_delegate_save_key_to_line(0x7B000003u, 0x2399BE55u, true));  // 0x7B building
    CHECK(creations::should_delegate_save_key_to_line(0x7C000004u, 0x2B978C46u, true));  // 0x7C line creature
    CHECK(!creations::should_delegate_save_key_to_line(0x7B000002u, 0x24682294u, false));
    CHECK(!creations::should_delegate_save_key_to_line(0x7D000005u, 0x24682294u, true));
    CHECK(!creations::should_delegate_save_key_to_line(0x7A000006u, 0x2B978C46u, true));

    // CORE-11: Guest Creature parts sync gating in Own Progress + Cell->Creature carryover world-switch hygiene
    CHECK(parts::should_sync_guest_creature_parts(false, false));
    CHECK(!parts::should_sync_guest_creature_parts(true, false));
    CHECK(!parts::should_sync_guest_creature_parts(false, true));
    CHECK(!parts::should_sync_guest_creature_parts(true, true));
    // Preserve across Cell -> Editor -> Load -> Creature (same world)
    CHECK(!parts::should_clear_cell_carryover(0x01654C00u, 0x1111u, 0x1111u)); // kCell
    CHECK(!parts::should_clear_cell_carryover(0x00DBDBA1u, 0x1111u, 0x1111u)); // kEditor
    CHECK(!parts::should_clear_cell_carryover(0x00DBDBA0u, 0x1111u, 0x1111u)); // kEdit
    CHECK(!parts::should_clear_cell_carryover(0x01654C10u, 0x1111u, 0u));      // kLoad
    CHECK(!parts::should_clear_cell_carryover(0x01654C01u, 0x1111u, 0x1111u)); // kCreature same world
    CHECK(!parts::should_clear_cell_carryover(0x01654C01u, 0x1111u, 0u));      // kCreature world unknown yet
    // Clear on Menu / Tribe / Civ / Space / Scenario or different Creature world
    CHECK(parts::should_clear_cell_carryover(0x01654C01u, 0x1111u, 0x2222u));  // kCreature different world
    CHECK(parts::should_clear_cell_carryover(0x01654C07u, 0x1111u, 0u));       // kMenu
    CHECK(parts::should_clear_cell_carryover(0x01654C02u, 0x1111u, 0x1111u));  // kTribe
    CHECK(parts::should_clear_cell_carryover(0x01654C04u, 0x1111u, 0x1111u));  // kCiv
    CHECK(parts::should_clear_cell_carryover(0x01654C05u, 0x1111u, 0x1111u));  // kSpace
    CHECK(parts::should_clear_cell_carryover(0x01654C06u, 0x1111u, 0x1111u));  // kScenario

    // BUG-1848 / BUG-0076: restore host-stored creature on clean rejoin, but never override explicit "none" in this run
    // or an active starter-tier session reset.
    CHECK(creations::should_restore_world_creature(0x290225CDu, 0u, true, 0x065CBE70u, false, true, 0u, false));
    CHECK(creations::should_restore_world_creature(0x290225CDu, 0u, true, 0x065CBE70u, false, false, 0u, false));
    CHECK(!creations::should_restore_world_creature(0u, 0u, true, 0x065CBE70u, false, false, 0u, false));
    CHECK(!creations::should_restore_world_creature(0x290225CDu, 0x11111111u, true, 0x065CBE70u, false, false, 0u, false));
    CHECK(!creations::should_restore_world_creature(0x290225CDu, 0u, false, 0x22222222u, false, false, 0u, false));
    CHECK(!creations::should_restore_world_creature(0x290225CDu, 0u, true, 0x065CBE70u, true, true, 0u, false));
    CHECK(!creations::should_restore_world_creature(0x290225CDu, 0u, true, 0x065CBE70u, false, true, 0u, true));
}

static void test_net01_symmetry_and_live_tier()
{
    printf("NET-01 bem symmetry dedup and live tier budget rules\n");
    constexpr uint32_t kPartGrp = 0x40626000u;
    model_paint::BemModel bm;
    bm.version = 5;
    bm.block_count = 6;
    bm.blocks.assign(bm.block_count * model_paint::kBemBlockBytes, 0);
    auto set_blk = [&](uint32_t idx, uint32_t grp, uint32_t id, uint32_t sym) {
        uint8_t* p = bm.blocks.data() + (size_t)idx * model_paint::kBemBlockBytes;
        model_paint::put_u32_le(p + 0, grp);
        model_paint::put_u32_le(p + 4, id);
        model_paint::put_u32_le(p + 8, 0xFFFFFFFFu);
        model_paint::put_u32_le(p + 12, sym);
    };
    // Symmetric pair of eyes (0 <-> 1), symmetric pair of legs (2 <-> 3), single mouth (4),
    // and a crafted mismatched sym link (5 pointing at 4 with different part id -> must still count!).
    set_blk(0, kPartGrp, 0x1001u, 1u);
    set_blk(1, kPartGrp, 0x1001u, 0u);
    set_blk(2, kPartGrp, 0x2002u, 3u);
    set_blk(3, kPartGrp, 0x2002u, 2u);
    set_blk(4, kPartGrp, 0x3003u, 0xFFFFFFFFu);
    set_blk(5, kPartGrp, 0x4004u, 4u);

    auto raw = model_paint::bem_parts(bm, kPartGrp);
    CHECK(raw.size() == 6u);
    CHECK(raw[0].sym_idx == 1u && raw[4].sym_idx == 0xFFFFFFFFu);

    // Symmetry-deduped summary counts each symmetric pair once (0+1 -> 1, 2+3 -> 1, 4 -> 1, 5 -> 1)
    auto dedup = model_paint::bem_parts_dedup_symmetry(bm, kPartGrp);
    CHECK(dedup.size() == 4u);
    CHECK(dedup[0].id == 0x1001u && dedup[1].id == 0x2002u && dedup[2].id == 0x3003u && dedup[3].id == 0x4004u);

    // Reverse crafted spoof: block 4 pointing sym_idx=5 (different id) must NOT hide block 5
    set_blk(4, kPartGrp, 0x3003u, 5u);
    set_blk(5, kPartGrp, 0x4004u, 4u);
    auto dedup2 = model_paint::bem_parts_dedup_symmetry(bm, kPartGrp);
    CHECK(dedup2.size() == 4u);

    // Encoded .bem round-trip preserves mSymmetricIndex
    std::vector<uint8_t> enc;
    CHECK(model_paint::encode_bem(bm, enc));
    model_paint::BemModel dec;
    CHECK(model_paint::decode_bem(enc, dec));
    CHECK(model_paint::bem_parts_dedup_symmetry(dec, kPartGrp).size() == 4u);

    // Brain 0 starter guard: still blocks Tier-5 / high-ability / outfitted starters
    CHECK(model_paint::creature_live_tier_exceeded(0, 50.f, 0.f, 50, 600, 5, false, false));
    CHECK(model_paint::creature_live_tier_exceeded(0, 50.f, 0.f, 50, 100, 4, false, false));
    CHECK(model_paint::creature_live_tier_exceeded(0, 50.f, 0.f, 50, 100, 1, true, false));
    CHECK(!model_paint::creature_live_tier_exceeded(0, 50.f, 0.f, 50, 150, 2, false, false));

    // Spent DNA must not penalize evolved creatures: Brain 2 with 0 unspent DNA and 850 DNA parts passes
    CHECK(!model_paint::creature_live_tier_exceeded(2, 0.f, 0.f, 800, 850, 4, false, false));
    // Brain 4 (Creature->Tribe Tier-5 rejoin) allows full Tier-5 non-outfitted creatures even at 0 unspent DNA
    CHECK(!model_paint::creature_live_tier_exceeded(4, 0.f, 0.f, 200, 2200, 5, false, false));
    // Recorded world species (worlds.ini / species_line) is always exempt on rejoin (even with outfit at transition)
    CHECK(!model_paint::creature_live_tier_exceeded(4, 0.f, 0.f, 0, 2500, 5, true, true));
    CHECK(!model_paint::creature_live_tier_exceeded(0, 0.f, 0.f, 0, 800, 5, false, true));

    // Lobby starter-tier warning suppressed when world already has recorded progress
    CHECK(model_paint::lobby_starter_warn_allowed(false, false, false));
    CHECK(!model_paint::lobby_starter_warn_allowed(true, false, false));
    CHECK(!model_paint::lobby_starter_warn_allowed(false, true, false));
    CHECK(!model_paint::lobby_starter_warn_allowed(false, false, true));
}

static void test_net03_bundle_and_apply_queue_caps()
{
    printf("NET-03 bundle relay and apply queue OOM caps\n");
    constexpr size_t k8MiB = 8u << 20;
    constexpr size_t k1MiB = 1u << 20;

    // Player creation kinds (0..2) coalesce by (owner, kind) regardless of id; world/peer species do not
    CHECK(model_paint::bundle_coalesces_by_owner_kind(0, 3));
    CHECK(model_paint::bundle_coalesces_by_owner_kind(1, 3));
    CHECK(model_paint::bundle_coalesces_by_owner_kind(2, 3));
    CHECK(!model_paint::bundle_coalesces_by_owner_kind(3, 3));
    CHECK(!model_paint::bundle_coalesces_by_owner_kind(13, 3));

    // Per-peer 16 MiB cap blocks 3rd 8 MiB bundle (preventing 128 x 8 MiB = 1 GiB OOM)
    CHECK(model_paint::bundle_queue_can_accept(0, 0, 0, false, 0, k8MiB));
    CHECK(model_paint::bundle_queue_can_accept(1, k8MiB, k8MiB, false, 0, k8MiB));
    CHECK(!model_paint::bundle_queue_can_accept(2, 2 * k8MiB, 2 * k8MiB, false, 0, k8MiB));
    // Replacing an existing 8 MiB entry with a new 8 MiB entry stays within cap
    CHECK(model_paint::bundle_queue_can_accept(2, 2 * k8MiB, 2 * k8MiB, true, k8MiB, k8MiB));
    // Global 32 MiB cap across multiple peers blocks 5th 8 MiB entry even when peer queue is empty
    CHECK(!model_paint::bundle_queue_can_accept(0, 0, 4 * k8MiB, false, 0, k8MiB));
    // Entry cap per peer enforced
    CHECK(!model_paint::bundle_queue_can_accept(model_paint::kBundleOutMaxEntriesPerPeer, 64 * 1024, 64 * 1024, false,
                                                0, 1024));
    // Replacing an existing entry at entry cap still succeeds when bytes fit
    CHECK(model_paint::bundle_queue_can_accept(model_paint::kBundleOutMaxEntriesPerPeer, 64 * 1024, 64 * 1024, true,
                                               1024, 1024));
    // Zero-byte or oversized (> per-peer cap) bundle rejected
    CHECK(!model_paint::bundle_queue_can_accept(0, 0, 0, false, 0, 0));
    CHECK(!model_paint::bundle_queue_can_accept(0, 0, 0, false, 0, model_paint::kBundleOutMaxBytesPerPeer + 1));

    // Apply queue caps (64 entries / 16 MiB) + in-place replacement
    CHECK(model_paint::apply_queue_can_accept(0, 0, false, 0, k8MiB));
    CHECK(model_paint::apply_queue_can_accept(1, k8MiB, false, 0, k8MiB));
    CHECK(!model_paint::apply_queue_can_accept(2, 2 * k8MiB, false, 0, k1MiB));
    CHECK(model_paint::apply_queue_can_accept(2, 2 * k8MiB, true, k8MiB, k8MiB));
    CHECK(!model_paint::apply_queue_can_accept(model_paint::kApplyOpsMaxEntries, 64 * 1024, false, 0, 1024));
    CHECK(model_paint::apply_queue_can_accept(model_paint::kApplyOpsMaxEntries, 64 * 1024, true, 1024, 1024));
    CHECK(model_paint::kApplyOpsPerTask >= 1 && model_paint::kApplyOpsPerTask <= 8);
}

static void test_e1_save_line_keys_and_own_line_snapshot()
{
    printf("Stage E1 immutable SaveLineKeys and OwnLineSnapshot (creations -> species_line removal)\n");
    constexpr uint32_t kBld = 0x2399BE55u;
    constexpr uint32_t kBldG = 0x40636200u;
    constexpr uint32_t kCll = 0x3D97A8E4u;
    constexpr uint32_t kCllG = 0x40616200u;

    // 5 transferred creation sets + description (guest 0x7C creature, tribe outfit 0x7B, civ outfit 0x7B,
    // vehicle 0x7B, building 0x7B, plus historical cell/description pair from a player who left).
    creations::SaveLineKeys snap;
    const uint32_t kGuestCrt = 0x7C111111u;
    const uint32_t kTribeOut = shared_instance(0x100001u);
    const uint32_t kCivOut = shared_instance(0x100002u);
    const uint32_t kCivVeh = shared_instance(0x100003u);
    const uint32_t kCivBld = shared_instance(0x100004u);
    const uint32_t kHistCrt = 0x7C222222u;
    snap.shared_instances = {kTribeOut, kCivOut, kCivVeh, kCivBld};
    snap.pairs = {{kHistCrt, kCrtG}, {kGuestCrt, kCrtG}};
    std::sort(snap.pairs.begin(), snap.pairs.end());
    snap.exact = {{kGuestCrt, kCrt, kCrtG}, {kCivVeh, kVeh, kVehG}, {kCivBld, kBld, kBldG}};
    std::sort(snap.exact.begin(), snap.exact.end());

    // All 5 active/historical species-line creation types delegate to species_line/civ_own_designs filters
    CHECK(snap.contains(kGuestCrt, kCrt, kCrtG));
    CHECK(creations::should_delegate_save_key_to_line(kGuestCrt, kCrt, snap.contains(kGuestCrt, kCrt, kCrtG)));
    CHECK(creations::should_delegate_save_key_to_line(kTribeOut, kCrt, snap.contains(kTribeOut, kCrt, kCrtG)));
    CHECK(creations::should_delegate_save_key_to_line(kCivOut, kCrt, snap.contains(kCivOut, kCrt, kCrtG)));
    CHECK(creations::should_delegate_save_key_to_line(kCivVeh, kVeh, snap.contains(kCivVeh, kVeh, kVehG)));
    CHECK(creations::should_delegate_save_key_to_line(kCivBld, kBld, snap.contains(kCivBld, kBld, kBldG)));
    CHECK(creations::should_delegate_save_key_to_line(kHistCrt, kCrt, snap.contains(kHistCrt, kCrt, kCrtG)));

    // Temporary non-line keys (0x7A captain, 0x7D host remap, non-line 0x7C cell, unknown 0x7B) are NOT
    // delegated so creations_save_key_filter strips them cleanly to orig/world/zero.
    CHECK(!snap.contains(0x7A000001u, kCrt, kCrtG));
    CHECK(!creations::should_delegate_save_key_to_line(0x7A000001u, kCrt, snap.contains(0x7A000001u, kCrt, kCrtG)));
    CHECK(!snap.contains(0x7D000002u, kVeh, kVehG));
    CHECK(!creations::should_delegate_save_key_to_line(0x7D000002u, kVeh, snap.contains(0x7D000002u, kVeh, kVehG)));
    CHECK(!creations::should_delegate_save_key_to_line(0x7C999999u, kCll, snap.contains(0x7C999999u, kCll, kCllG)));
    CHECK(!snap.contains(shared_instance(0x999999u), kCrt, kCrtG));
    CHECK(!snap.contains(0u, kCrt, kCrtG));

    // Cleared snapshot after save completion delegates nothing
    creations::SaveLineKeys empty;
    CHECK(empty.empty());
    CHECK(!empty.contains(kGuestCrt, kCrt, kCrtG));
    CHECK(!empty.contains(kTribeOut, kCrt, kCrtG));

    // OwnLineSnapshot: guest species, editor return, host-accepted 5 sets, and session-end reset
    creations::OwnLineSnapshot own;
    CHECK(!own.has_line_progress());
    CHECK(!own.is_exempt_creature(0x06111111u));
    CHECK(!own.is_exempt_creature(0u));

    // Host responds kStored -> own_ready becomes true; creature and tribe outfit exempt on rejoin/editor return
    own.own_ready = true;
    own.own_creature = 0x06111111u;
    own.own_tribe = 0x06222222u;
    own.host_took_own = {0x06222222u, 0x06333333u, 0x06444444u, 0x06555555u, 0x06666666u};
    CHECK(own.has_line_progress());
    CHECK(own.is_exempt_creature(0x06111111u));
    CHECK(own.is_exempt_creature(0x06222222u));
    CHECK(own.is_exempt_creature(0x06333333u));
    CHECK(own.is_exempt_creature(0x06666666u));
    CHECK(!own.is_exempt_creature(0x06777777u));

    // Editor return replaces own_creature -> newly returned creation becomes exempt
    own.own_creature = 0x06888888u;
    CHECK(own.is_exempt_creature(0x06888888u));
    CHECK(!own.is_exempt_creature(0x06111111u));

    // Session reset clears all own-line exemptions
    own = {};
    CHECK(!own.has_line_progress());
    CHECK(!own.is_exempt_creature(0x06888888u));
    CHECK(!own.is_exempt_creature(0x06333333u));
}

// Exercise production mods/coop/species_line.cpp host/guest store binding, kStored handling, and own_tick.
namespace species_line_harness {
namespace net {
using ::net::Reader;
using ::net::Writer;
} // namespace net
namespace modes {
constexpr uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04,
                   kSpace = 0x1654C05, kMenu = 0x2CCD1D2;
static std::string g_world_name = "alpha.spo";
static std::string current_world_name() { return g_world_name; }
static uint32_t current_world()
{
    if (g_world_name.empty())
        return 0u;
    uint32_t h = 2166136261u;
    for (unsigned char c : g_world_name)
        h = (h ^ c) * 16777619u;
    return h ? h : 1u;
}
} // namespace modes
namespace own_world {
static bool g_elsewhere = false, g_host_left = false;
static bool elsewhere() { return g_elsewhere; }
static bool host_left() { return g_host_left; }
} // namespace own_world
namespace game {
static uint32_t g_mode = modes::kCiv;
static uint32_t mode_id() { return g_mode; }
} // namespace game
namespace creations {
static std::vector<uint32_t> g_restored_creatures;
static void restore_world_creature(uint32_t inst) { g_restored_creatures.push_back(inst); }
} // namespace creations
namespace store {
static pstore::Store g_mem;
static bool g_open = true;
static uint32_t g_serial = 1;
static int64_t g_now = 100;
static pstore::Store* world() { return g_open ? &g_mem : nullptr; }
static uint32_t serial() { return g_serial; }
static std::string key_of(uint8_t id)
{
    if (id == 0)
        return "host";
    if (id == 1)
        return "s:0000000000000001";
    if (id == 2)
        return "s:0000000000000002";
    return "";
}
static int64_t now_unix() { return g_now; }
} // namespace store

namespace species {
using ::species::civ_ref;
using ::species::decode;
using ::species::encode;
using ::species::kMaxDesigns;
using ::species::kRow;
using ::species::kStored;
using ::species::kStoreFeature;
using ::species::kStoreVersion;
using ::species::Ref;
using ::species::resolved;
using ::species::Row;
using ::species::shared_instance;
using ::species::tribe_ref;

struct Key {
    uint32_t instance = 0, type = 0, group = 0;
};
struct Info {
    uint8_t id = 0;
};
struct MockSession {
    uint8_t my = 1;
    std::vector<Info> roster{{0}, {1}};
    uint8_t my_id() const { return my; }
    const std::vector<Info>& players() const { return roster; }
    std::string name_of(uint8_t id) const { return id == 1 ? "Guest" : "Other"; }
};
static MockSession g_sess, *S = &g_sess;
enum { SK_INFO, SK_WARN };
static int g_mod = 0, *M = &g_mod;
struct MockHost {
    double now = 100.0;
    double time_seconds() const { return now; }
    void log(int*, int, const char*, ...) {}
    void (*run_outside_frame)(void (*)(void*), void*) = nullptr;
};
static MockHost g_host, *H = &g_host;
static bool g_host_role = true;
static bool g_line_fix = true, g_row_cleared_fix = true;
static bool is_host() { return g_host_role; }
static bool is_guest() { return !g_host_role; }
static bool line_allowed() { return true; }
static double g_res_next = 0;
static uint32_t g_live_creature = 42;
static uint32_t own_creature() { return g_live_creature; }
static Key key_of_ref(const Ref& f) { return {f.own, f.type, f.group}; }
static void publish_own_line() {}
static void host_prune() {}
static void drain_out_peer(uint8_t) {}
static bool host_known(uint32_t) { return true; }

struct CapturedRow {
    int to = 0;
    uint8_t kind = 0;
    uint8_t pid = 0;
    std::vector<uint8_t> bytes;
};
struct CapturedBundle {
    uint8_t peer = 0;
    uint8_t owner = 0;
    uint32_t shared = 0;
    std::vector<uint8_t> data;
};
static std::vector<CapturedRow> g_sent_rows;
static std::vector<CapturedBundle> g_sent_bundles;

static void queue_bundle(uint8_t peer, uint8_t owner, uint32_t shared, const std::vector<uint8_t>& data)
{
    g_sent_bundles.push_back({peer, owner, shared, data});
}
static void queue_row(uint8_t peer, uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    g_sent_rows.push_back({peer, kind, pid, bytes});
}
static void broadcast_row_ordered(uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    g_sent_rows.push_back({-1, kind, pid, bytes});
}
static void send_row(int to, uint8_t kind, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    g_sent_rows.push_back({to, kind, pid, bytes});
}
static uint32_t own_pack(const Key& k);

#define SPECIES_LINE_TEST_ONLY
#include "species_line.cpp"
#undef SPECIES_LINE_TEST_ONLY

static uint32_t own_pack(const Key& k)
{
    uint32_t sh = shared_instance(k.instance);
    g_own_bundles[sh] = {1, 2, 3, 4};
    return sh;
}

static void reset_harness()
{
    g_rows.clear();
    g_reg.clear();
    g_reg_failed.clear();
    g_own = Row{};
    g_own_bundles.clear();
    g_stored_seen = false;
    g_own_local_edit_before_stored = false;
    g_stored_creature = 0;
    g_stored_creature_world = 0;
    g_own_sent.clear();
    g_own_sent_any = false;
    g_own_bundles_sent.clear();
    g_own_next = 0;
    g_bundles.clear();
    g_row_sent.clear();
    g_offered.clear();
    g_row_confirmed.clear();
    g_store_serial = 0;
    g_store_world.clear();
    g_seen_at.clear();
    g_own_pack_queued = false;
    ++g_line_gen;
    g_own_pack_gen = 0;
    g_sent_rows.clear();
    g_sent_bundles.clear();
    creations::g_restored_creatures.clear();
    store::g_mem = pstore::Store{};
    store::g_open = true;
    store::g_serial = 1;
    store::g_now = 100;
    modes::g_world_name = "alpha.spo";
    own_world::g_elsewhere = false;
    own_world::g_host_left = false;
    game::g_mode = modes::kCiv;
    g_host.now = 100.0;
    g_host_role = true;
    g_live_creature = 42;
}

static void deliver_row(uint8_t kind, uint8_t from, uint8_t pid, const std::vector<uint8_t>& bytes)
{
    net::Writer w;
    w.u8(pid);
    w.u16((uint16_t)bytes.size());
    if (!bytes.empty())
        w.raw(bytes.data(), bytes.size());
    net::Reader r(w.data.data(), w.data.size());
    take_row(kind, from, r);
}
} // namespace species
} // namespace species_line_harness

static void test_bug2203_campaign_switch_species_line()
{
    printf("BUG-2203: species_line campaign binding across kStored, post-offer saves, first save, and stage changes\n");
    using namespace species_line_harness;
    using namespace species_line_harness::species;

    const std::string kGuestKey = "s:0000000000000001";
    auto make_design_row = [](uint32_t creature, uint32_t design_inst) {
        Row r;
        r.creature = creature;
        r.designs[99] = {design_inst, 1, 1, shared_instance(design_inst), 0};
        return r;
    };
    auto read_store_design = [&](const pstore::Store& s, uint32_t& out_design) -> bool {
        const pstore::Record* rec = s.get(kGuestKey, kStoreFeature);
        if (!rec)
            return false;
        Row r;
        if (!decode(rec->data, r) || !r.designs.count(99))
            return false;
        out_design = r.designs.at(99).own;
        return true;
    };

    // 1. Regression: Campaign A (design 101) -> Campaign B (design 202) in one session.
    // Host offers B's kStored (202), then saves B BEFORE any fresh kRow from guest -> B MUST keep 202 on disk & reload!
    reset_harness();
    Row rowA = make_design_row(42, 101);
    Row rowB = make_design_row(42, 202);
    store::g_mem.reset("game1/alpha.spo");
    CHECK(store::g_mem.put(kGuestKey, "Guest", kStoreFeature, kStoreVersion, encode(rowA), 10, true));
    store::g_serial = 1;
    // Host opens A, offers A's kStored (101), guest takes 101 and publishes 101 to Host.
    g_host_role = true;
    host_tick();
    CHECK(g_sent_rows.size() == 1 && g_sent_rows.back().kind == kStored);
    auto kstored_A = g_sent_rows.back().bytes;
    g_host_role = false;
    deliver_row(kStored, 0, 1, kstored_A);
    CHECK(g_own.designs.count(99) && g_own.designs.at(99).own == 101);
    g_host_role = true;
    deliver_row(kRow, 1, 1, encode(rowA));
    CHECK(g_rows.count(1) && g_rows.at(1).designs.at(99).own == 101);

    // Switch Host to Campaign B (stored design 202).
    store::g_mem.reset("game2/beta.spo");
    CHECK(store::g_mem.put(kGuestKey, "Guest", kStoreFeature, kStoreVersion, encode(rowB), 20, true));
    store::g_serial = 2;
    modes::g_world_name = "beta.spo";
    g_sent_rows.clear();

    // Save B BEFORE offer: B must keep 202.
    store_save(store::g_mem, 21);
    uint32_t saved_d = 0;
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 202);

    // Host offers B's kStored (202).
    host_tick();
    std::vector<uint8_t> kstored_B;
    bool offered_B = false;
    for (const auto& m : g_sent_rows) {
        if (m.kind == kStored && m.pid == 1) {
            offered_B = true;
            kstored_B = m.bytes;
        }
    }
    CHECK(offered_B);

    // Save B AFTER kStored offer and BEFORE guest sends any new kRow -> B MUST STILL KEEP 202!
    store_save(store::g_mem, 22);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 202);
    // Round-trip reload of B's serialized text confirms 202 survives reload!
    pstore::Store reloaded_B;
    CHECK(reloaded_B.parse(store::g_mem.text(), "game2/beta.spo") == pstore::Parsed::Ok);
    CHECK(read_store_design(reloaded_B, saved_d) && saved_d == 202);

    // Guest retaining A's design 101 receives B's kStored (202) -> MUST accept 202 (not keep 101) and publish 202!
    g_host_role = false;
    g_sent_rows.clear();
    g_sent_bundles.clear();
    deliver_row(kStored, 0, 1, kstored_B);
    CHECK(g_own.designs.count(99) && g_own.designs.at(99).own == 202);
    own_tick(101.0); // packs 202
    own_tick(102.0); // sends 202 bundle + row
    CHECK(g_sent_bundles.size() == 1 && g_sent_rows.size() == 1);
    Row pub_B;
    CHECK(decode(g_sent_rows.back().bytes, pub_B) && pub_B.designs.count(99) && pub_B.designs.at(99).own == 202);

    // Once guest edits B to 203 and sends fresh kRow for B, Host accepts and saves 203 to B.
    Row rowB2 = make_design_row(42, 203);
    g_host_role = true;
    deliver_row(kRow, 1, 1, encode(rowB2));
    store_save(store::g_mem, 23);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 203);

    // 2. Regression: Switch from B (design 203) to EMPTY Campaign C (no stored guest row).
    store::g_mem.reset("game3/empty.spo");
    store::g_serial = 3;
    modes::g_world_name = "empty.spo";
    g_sent_rows.clear();
    host_tick();
    std::vector<uint8_t> kstored_C;
    bool offered_C = false;
    for (const auto& m : g_sent_rows) {
        if (m.kind == kStored && m.pid == 1) {
            offered_C = true;
            kstored_C = m.bytes;
        }
    }
    CHECK(offered_C && kstored_C.empty());
    // Saving empty C before guest reply must NOT write B's 203 into C!
    store_save(store::g_mem, 30);
    CHECK(!store::g_mem.get(kGuestKey, kStoreFeature));
    // Guest receiving empty C's kStored must clear B's stale designs!
    g_host_role = false;
    deliver_row(kStored, 0, 1, kstored_C);
    CHECK(g_own.designs.empty());

    // 3. Regression: Pre-offer stale kRow from A arriving after Host opened B (before host_tick offers B) is refused,
    // and saving even after host_tick offers B still keeps 202 intact.
    reset_harness();
    store::g_mem.reset("game1/alpha.spo");
    store::g_serial = 1;
    g_host_role = true;
    host_tick();
    deliver_row(kRow, 1, 1, encode(rowA));
    store::g_mem.reset("game2/beta.spo");
    CHECK(store::g_mem.put(kGuestKey, "Guest", kStoreFeature, kStoreVersion, encode(rowB), 40, true));
    store::g_serial = 2;
    // Host has NOT run host_tick() for B yet; stale kRow (101) arrives from A.
    deliver_row(kRow, 1, 1, encode(rowA));
    CHECK(g_rows.empty());
    host_tick();
    store_save(store::g_mem, 41);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 202);

    // 3b. Regression (hot-join / menu reload / stage transition / A->B kStored arrival before world load):
    // Guest kWorldChange through kMenu or planet load MUST NOT clear g_stored_seen or host-authoritative kStored;
    // otherwise host keeps pid in g_offered and guest own_tick/civedit stay permanently deadlocked.
    {
        lifecycle::Ctx wc;
        wc.event = lifecycle::kWorldChange;

        // (i) Hot-join: guest connects while in another world, gets empty kStored, then goes old_world -> kMenu -> host_world.
        reset_harness();
        g_host_role = false;
        species_line_harness::game::g_mode = modes::kCiv;
        modes::g_world_name = "other.spo";
        deliver_row(kStored, 0, 1, {});
        CHECK(own_ready());
        species_line_harness::game::g_mode = modes::kMenu;
        modes::g_world_name = "SaveGame";
        lifecycle::fire(wc, true);
        CHECK(own_ready());
        species_line_harness::game::g_mode = modes::kCiv;
        modes::g_world_name = "tavael.spo";
        lifecycle::fire(wc, true);
        CHECK(own_ready());
        CHECK(set_civ_outfit({606, 1, 1}));
        g_sent_rows.clear();
        g_sent_bundles.clear();
        own_tick(200.0);
        CHECK(g_sent_rows.size() == 1);
        Row pub_hot;
        CHECK(!g_sent_rows.empty() && decode(g_sent_rows.back().bytes, pub_hot) && pub_hot.civ.own == 606);

        // (ii) Same-campaign stage transition (Tribe -> kMenu -> Civ): own_ready stays true and new Civ designs publish.
        species_line_harness::game::g_mode = modes::kTribe;
        modes::g_world_name = "zorispe.spo";
        lifecycle::fire(wc, true);
        species_line_harness::game::g_mode = modes::kMenu;
        modes::g_world_name = "SaveGame";
        lifecycle::fire(wc, true);
        species_line_harness::game::g_mode = modes::kCiv;
        modes::g_world_name = "zorispe.spo";
        lifecycle::fire(wc, true);
        CHECK(own_ready());
        CHECK(set_design(99, {707, 1, 1}));
        g_sent_rows.clear();
        own_tick(205.0);
        CHECK(g_sent_rows.size() == 1);
        Row pub_civ;
        CHECK(!g_sent_rows.empty() && decode(g_sent_rows.back().bytes, pub_civ) && pub_civ.designs.count(99) &&
              pub_civ.designs.at(99).own == 707);

        // (iii) Host campaign switch A -> B where kStored(B) arrives while guest is still in A, then guest loads B via kMenu.
        modes::g_world_name = "alpha.spo";
        deliver_row(kStored, 0, 1, encode(rowB));
        CHECK(own_ready() && g_own.designs.count(99) && g_own.designs.at(99).own == 202);
        species_line_harness::game::g_mode = modes::kMenu;
        modes::g_world_name = "SaveGame";
        lifecycle::fire(wc, true);
        species_line_harness::game::g_mode = modes::kCiv;
        modes::g_world_name = "beta.spo";
        lifecycle::fire(wc, true);
        CHECK(own_ready() && g_own.designs.count(99) && g_own.designs.at(99).own == 202);
        g_sent_rows.clear();
        g_sent_bundles.clear();
        own_tick(210.0); // packs 202
        own_tick(211.0); // sends 202
        CHECK(g_sent_bundles.size() == 1 && g_sent_rows.size() == 1);
        Row pub_sw;
        CHECK(!g_sent_rows.empty() && decode(g_sent_rows.back().bytes, pub_sw) && pub_sw.designs.count(99) &&
              pub_sw.designs.at(99).own == 202);
    }
    // Control: store_adopt clears old confirmed row so adopted stored line can be re-offered cleanly.
    reset_harness();
    g_host_role = true;
    host_tick();
    deliver_row(kRow, 1, 1, encode(rowB));
    CHECK(g_rows.count(1) == 1);
    store_adopt("s:0000000000000099", kGuestKey);
    CHECK(!g_offered.count(1) && !g_row_confirmed.count(1) && !g_rows.count(1));

    // 3c. Control: Menu-time empty offer followed by loading an existing saved campaign B (202) still offers 202.
    reset_harness();
    store::g_open = false;
    store::g_serial = 0;
    species_line_harness::game::g_mode = modes::kMenu;
    g_host_role = true;
    g_host.now = 100.0;
    host_tick();
    g_host.now = 111.0;
    host_tick();
    CHECK(g_offered.count(1) == 1);
    store::g_mem.reset("game2/beta.spo");
    CHECK(store::g_mem.put(kGuestKey, "Guest", kStoreFeature, kStoreVersion, encode(rowB), 45, true));
    store::g_open = true;
    store::g_serial = 1;
    species_line_harness::game::g_mode = modes::kCiv;
    g_sent_rows.clear();
    host_tick();
    store_save(store::g_mem, 46);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 202);

    // 4. Control: First save of a brand-new unsaved campaign preserves guest designs published before the slot opened.
    reset_harness();
    store::g_open = false;
    store::g_serial = 0;
    g_host_role = true;
    g_host.now = 100.0;
    host_tick(); // starts 10 s timer
    g_host.now = 111.0;
    host_tick(); // sends empty kStored for brand-new unsaved world
    CHECK(g_offered.count(1) == 1);
    Row rowNew = make_design_row(42, 303);
    deliver_row(kRow, 1, 1, encode(rowNew));
    CHECK(g_rows.count(1) && g_rows.at(1).designs.at(99).own == 303);
    // First save opens brand-new empty store ("game4/fresh.spo", serial=1): opened() + save() MUST save 303!
    store::g_mem.reset("game4/fresh.spo");
    store::g_open = true;
    store::g_serial = 1;
    sync_store_serial();
    store_save(store::g_mem, 50);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 303);
    // Repeat save keeps 303 intact.
    store_save(store::g_mem, 51);
    CHECK(read_store_design(store::g_mem, saved_d) && saved_d == 303);

    // 5. Control: Same-campaign stage change (Tribe -> Civ on "game4/fresh.spo", even with store serial reopen) preserves rows!
    species_line_harness::game::g_mode = modes::kTribe;
    Row rowStage = rowNew;
    rowStage.tribe = tribe_ref(rowStage, 505, 1, 1, shared_instance(505));
    deliver_row(kRow, 1, 1, encode(rowStage));
    species_line_harness::game::g_mode = modes::kCiv;
    store::g_serial = 2; // same world "game4/fresh.spo" reopened
    sync_store_serial();
    store_save(store::g_mem, 60);
    const pstore::Record* rec = store::g_mem.get(kGuestKey, kStoreFeature);
    Row got_stage;
    CHECK(rec && decode(rec->data, got_stage) && got_stage.tribe.own == 505 && got_stage.designs.at(99).own == 303);
}

static void test_bug2204_space_design_publication_with_stored_creature()
{
    printf("BUG-2204: Space guest design publication with/without stored creature and planet-gated restore\n");
    using namespace species_line_harness;
    using namespace species_line_harness::species;
    auto& restored = species_line_harness::creations::g_restored_creatures;

    for (uint32_t stored_creature : {42u, 0u}) {
        reset_harness();
        g_host_role = false;
        species_line_harness::game::g_mode = modes::kSpace;
        modes::g_world_name = "alpha.spo";
        g_live_creature = stored_creature ? 77u : 0u; // distinct local Space creature must not overwrite stored 42

        Row stored;
        stored.creature = stored_creature;
        stored.designs[99] = {202, 1, 1, shared_instance(202), 0};
        deliver_row(kStored, 0, 1, encode(stored));

        CHECK(own_ready());
        CHECK(restored.empty());
        CHECK(g_stored_creature == stored_creature);

        // Edit design 99 -> 101 in Space and tick 60 times: design bundle + row MUST reach host in BOTH cases!
        CHECK(set_design(99, {101, 1, 1}));
        for (int i = 1; i <= 60; ++i)
            own_tick((double)i);

        CHECK(g_sent_bundles.size() == 1);
        CHECK(g_sent_rows.size() == 1);
        CHECK(restored.empty()); // NEVER restore creature while in Space
        if (!g_sent_rows.empty()) {
            Row sent;
            CHECK(decode(g_sent_rows.back().bytes, sent));
            CHECK(sent.designs.count(99) && sent.designs.at(99).own == 101);
            // Pending stored creature identity 42 must be preserved in the published row while deferred in Space!
            CHECK(sent.creature == stored_creature);
        }

        if (stored_creature != 0) {
            // Entering Civ on an UNRELATED planet (elsewhere) or while host_left MUST NOT restore creature 42.
            species_line_harness::game::g_mode = modes::kCiv;
            own_world::g_elsewhere = true;
            own_tick(61.0);
            CHECK(restored.empty() && g_stored_creature == stored_creature);

            own_world::g_elsewhere = false;
            own_world::g_host_left = true;
            own_tick(62.0);
            CHECK(restored.empty() && g_stored_creature == stored_creature);

            // Returning to the MATCHING host planet in Civ restores creature 42 exactly once.
            own_world::g_host_left = false;
            own_tick(63.0);
            CHECK(restored.size() == 1 && restored.back() == 42u);
            CHECK(g_stored_creature == 0);

            // Repeat tick does not restore a second time.
            own_tick(65.0);
            CHECK(restored.size() == 1);
        }
    }

    // Control: Hot-join on Guest's own Planet B (non-Space elsewhere, BUG-1867) STILL holds restoration and row send.
    reset_harness();
    g_host_role = false;
    species_line_harness::game::g_mode = modes::kCiv;
    modes::g_world_name = "other_planet.spo";
    own_world::g_elsewhere = true;
    Row stored;
    stored.creature = 42u;
    stored.designs[99] = {202, 1, 1, shared_instance(202), 0};
    deliver_row(kStored, 0, 1, encode(stored));
    CHECK(set_design(99, {101, 1, 1}));
    own_tick(1.0);
    own_tick(2.0);
    CHECK(restored.empty());
    CHECK(g_sent_bundles.empty() && g_sent_rows.empty());

    // Control: Switching from Space on alpha.spo to Civ on a DIFFERENT planet beta.spo never restores alpha's creature 42.
    reset_harness();
    g_host_role = false;
    species_line_harness::game::g_mode = modes::kSpace;
    modes::g_world_name = "alpha.spo";
    deliver_row(kStored, 0, 1, encode(stored));
    CHECK(g_stored_creature == 42u);
    species_line_harness::game::g_mode = modes::kCiv;
    modes::g_world_name = "beta.spo";
    lifecycle::Ctx wc;
    wc.event = lifecycle::kWorldChange;
    lifecycle::fire(wc, true);
    own_tick(10.0);
    CHECK(restored.empty() && g_stored_creature == 0);
}

static void test_bug2165_paced_creation_relay_owner_departure()
{
    printf("BUG-2165: paced creation relays pruned across destinations on owner departure\n");
    using namespace creations;

    // 1. Kind classification: player-owned kinds vs host design / world species kinds.
    CHECK(is_player_owned_relay_kind(0u));                  // kCreature
    CHECK(is_player_owned_relay_kind(1u));                  // kCell
    CHECK(is_player_owned_relay_kind(2u));                  // kUfo
    CHECK(is_player_owned_relay_kind(kWireCaptain));        // kKindCaptain
    CHECK(is_player_owned_relay_kind(kWireLineageCell));    // kKindLineageCell
    CHECK(!is_player_owned_relay_kind(kWireWorldSpecies));  // kWorldSpecies
    CHECK(!is_player_owned_relay_kind(kWireOwnSpecies));    // kOwnSpecies
    CHECK(!is_player_owned_relay_kind(kWireOwnDesign));     // kOwnDesign (owner = ModelKind!)
    CHECK(!is_player_owned_relay_kind(kWireHostProps));     // kKindHostProps
    CHECK(!is_player_owned_relay_kind(kWirePeerSpecies));   // kKindPeerSpecies

    auto payload = [](uint8_t tag) { return std::vector<uint8_t>{tag, 0xAA, 0xBB, 0xCC}; };

    // 2. Three-player scenario (host 0, owner A in slot 1, observer 2, observer 3):
    //    Replace owner A in slot 1 before paced drain -> no stale player-owned creation reaches observers,
    //    while unrelated owners, host design kinds (including owner == 1 = kMkCell!), and world species survive.
    {
        std::map<uint8_t, std::deque<PacedBundle>> q;
        // Player 1's own creations queued to observer 2 and observer 3 (delayed by backlog).
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 0u, 111u, payload(1)));               // kCreature owner=1
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 1u, 112u, payload(2)));               // kCell owner=1
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 2u, 113u, payload(3)));               // kUfo owner=1
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWireCaptain, 114u, payload(4)));     // captain owner=1
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWireLineageCell, 115u, payload(5))); // lineage cell owner=1
        CHECK(enqueue_paced_bundle_entry(q, 3u, 1u, 0u, 111u, payload(1)));               // observer 3 copy
        // Outgoing bundle destined TO player 1 (destination cleanup check).
        CHECK(enqueue_paced_bundle_entry(q, 1u, 3u, 0u, 333u, payload(9)));
        // Unrelated owner (player 3) queued to observer 2.
        CHECK(enqueue_paced_bundle_entry(q, 2u, 3u, 0u, 333u, payload(10)));
        // Host design kinds queued to observer 2 where owner byte == 1 (kMkCell), 2 (kMkUfo), 3 (kMkVehicle)!
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWireOwnDesign, 701u, payload(21)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 2u, kWireOwnDesign, 702u, payload(22)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 3u, kWireOwnDesign, 703u, payload(23)));
        // World species / host props / peer species queued to observer 2.
        CHECK(enqueue_paced_bundle_entry(q, 2u, 0u, kWireWorldSpecies, 801u, payload(31)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 0u, kWireOwnSpecies, 802u, payload(32)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 0u, kWireHostProps, 803u, payload(33)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWirePeerSpecies, 804u, payload(34)));

        // Player 1 departs before observer 2's backlog clears.
        prune_paced_bundle_queue_for_player(q, 1u);

        // Destination 1 is gone; observer 3 only held player 1's creature so observer 3's empty entry was cleaned.
        CHECK(!q.count(1u));
        CHECK(!q.count(3u));
        CHECK(q.count(2u) == 1u);

        // Observer 2 retains zero player-owned items for owner 1, and keeps all 8 surviving entries.
        const auto& dq2 = q.at(2u);
        CHECK(dq2.size() == 8u);
        bool saw_other_owner = false, saw_design_mk1 = false, saw_design_mk2 = false, saw_design_mk3 = false;
        bool saw_world_sp = false, saw_own_sp = false, saw_host_props = false, saw_peer_sp = false;
        for (const auto& e : dq2) {
            CHECK(!(is_player_owned_relay_kind(e.kind) && e.owner == 1u));
            if (e.kind == 0u && e.owner == 3u && e.id == 333u) saw_other_owner = true;
            if (e.kind == kWireOwnDesign && e.owner == 1u && e.id == 701u) saw_design_mk1 = true;
            if (e.kind == kWireOwnDesign && e.owner == 2u && e.id == 702u) saw_design_mk2 = true;
            if (e.kind == kWireOwnDesign && e.owner == 3u && e.id == 703u) saw_design_mk3 = true;
            if (e.kind == kWireWorldSpecies && e.id == 801u) saw_world_sp = true;
            if (e.kind == kWireOwnSpecies && e.id == 802u) saw_own_sp = true;
            if (e.kind == kWireHostProps && e.id == 803u) saw_host_props = true;
            if (e.kind == kWirePeerSpecies && e.id == 804u) saw_peer_sp = true;
        }
        CHECK(saw_other_owner && saw_design_mk1 && saw_design_mk2 && saw_design_mk3);
        CHECK(saw_world_sp && saw_own_sp && saw_host_props && saw_peer_sp);

        // Replacement player B joins slot 1 and posts creature 222 then updates to 223 before drain:
        // same-owner coalescing replaces 222 with 223 in-place.
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 0u, 222u, payload(40)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 0u, 223u, payload(41)));
        size_t owner1_creatures = 0;
        uint32_t owner1_id = 0;
        for (const auto& e : q.at(2u)) {
            if (e.kind == 0u && e.owner == 1u) {
                ++owner1_creatures;
                owner1_id = e.id;
            }
        }
        CHECK(owner1_creatures == 1u && owner1_id == 223u);
    }

    // 3. Separate destination departure control: observer 2 leaves while observer 3 stays ->
    //    observer 2's entire queue (including host designs & other owners) is dropped; observer 3 untouched.
    {
        std::map<uint8_t, std::deque<PacedBundle>> q;
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 0u, 111u, payload(1)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWireOwnDesign, 701u, payload(21)));
        CHECK(enqueue_paced_bundle_entry(q, 3u, 1u, 0u, 111u, payload(1)));
        CHECK(enqueue_paced_bundle_entry(q, 3u, 2u, kWireOwnDesign, 702u, payload(22)));

        prune_paced_bundle_queue_for_player(q, 2u);
        CHECK(!q.count(2u));
        CHECK(q.count(3u) == 1u && q.at(3u).size() == 2u);
        CHECK(q.at(3u)[0].owner == 1u && q.at(3u)[0].id == 111u);
        CHECK(q.at(3u)[1].kind == kWireOwnDesign && q.at(3u)[1].owner == 2u && q.at(3u)[1].id == 702u);
    }

    // 4. Drain-time absent-owner guard drops departed player-owned relays while keeping host designs & live owners.
    {
        std::map<uint8_t, std::deque<PacedBundle>> q;
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, 0u, 111u, payload(1)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 1u, kWireOwnDesign, 701u, payload(21)));
        CHECK(enqueue_paced_bundle_entry(q, 2u, 3u, 0u, 333u, payload(3)));
        CHECK(enqueue_paced_bundle_entry(q, 4u, 3u, 0u, 333u, payload(3))); // absent destination 4

        std::set<uint8_t> roster{0u, 2u, 3u}; // player 1 and destination 4 are absent
        prune_paced_bundle_queue_absent(q, [&](uint8_t id) { return roster.count(id) != 0; }, true);
        CHECK(!q.count(4u));
        CHECK(q.count(2u) == 1u && q.at(2u).size() == 2u);
        CHECK(q.at(2u)[0].kind == kWireOwnDesign && q.at(2u)[0].owner == 1u);
        CHECK(q.at(2u)[1].kind == 0u && q.at(2u)[1].owner == 3u);
    }
}

static void test_bug2245_host_design_not_own_no_livelock()
{
    printf("BUG-2245: kDesignNotOwn unblocks mirror creation immediately without 50s cooldown livelock\n");
    using namespace creations;

    // 1. Host resend cooldown applies to heavy kOwnDesign bundles, never to tiny kDesignNotOwn replies.
    CHECK(host_design_reply_uses_resend_cooldown(true));
    CHECK(!host_design_reply_uses_resend_cooldown(false));

    // 2. Non-base design (e.g. slot_cache ship or uninstalled pack ship): first ask waits, then kDesignNotOwn
    // immediately yields UseRawCooldown (pending=false) so mirrors & content-pack fallbacks spawn without stalling.
    HostDesignRetryState d;
    CHECK(step_host_design_lookup(d, 10.0) == HostDesignAction::AskHostPending);
    CHECK(step_host_design_lookup(d, 10.1) == HostDesignAction::WaitHostPending);
    note_design_not_own(d, false, 10.2);
    CHECK(!d.not_own && d.not_own_tries == 1 && d.not_own_until > 25.0);
    CHECK(step_host_design_lookup(d, 10.3) == HostDesignAction::UseRawCooldown);
    CHECK(step_host_design_lookup(d, 24.9) == HostDesignAction::UseRawCooldown);

    // 3. Background retry after 15 s still fires cleanly, and a 3rd kDesignNotOwn marks permanent UseRawDone.
    CHECK(step_host_design_lookup(d, 25.3) == HostDesignAction::AskHostPending);
    note_design_not_own(d, false, 25.4);
    CHECK(!d.not_own && d.not_own_tries == 2);
    CHECK(step_host_design_lookup(d, 25.5) == HostDesignAction::UseRawCooldown);
    CHECK(step_host_design_lookup(d, 40.5) == HostDesignAction::AskHostPending);
    note_design_not_own(d, false, 40.6);
    CHECK(d.not_own && d.not_own_tries == 3 && d.not_own_until == 0.0);
    CHECK(step_host_design_lookup(d, 40.7) == HostDesignAction::UseRawDone);

    // 4. VIS-04 control: if host later delivers kOwnDesign (d.ours set), lookup upgrades to UseRemapped.
    HostDesignRetryState d2;
    CHECK(step_host_design_lookup(d2, 10.0) == HostDesignAction::AskHostPending);
    note_design_not_own(d2, false, 10.1);
    CHECK(step_host_design_lookup(d2, 10.2) == HostDesignAction::UseRawCooldown);
    d2.ours = 0x7D123456u;
    d2.not_own_until = 0.0;
    CHECK(step_host_design_lookup(d2, 10.3) == HostDesignAction::UseRemapped);

    // 5. Base-game premade settles permanently on the very first kDesignNotOwn.
    HostDesignRetryState d3;
    CHECK(step_host_design_lookup(d3, 10.0) == HostDesignAction::AskHostPending);
    note_design_not_own(d3, true, 10.1);
    CHECK(d3.not_own && d3.not_own_until == 0.0);
    CHECK(step_host_design_lookup(d3, 10.2) == HostDesignAction::UseRawDone);
}

int main()
{
    test_picker_name();
    test_rules();
    test_creations();
    test_shared();
    test_format();
    test_store();
    test_creature_starter_filtering();
    test_store_reoffer_guard();
    test_session_reg_cache_reset();
    test_ephemeral_keys_and_dbpf_retire_fence();
    test_own_captain_restore_rules();
    test_cell_creature_twins_and_wobj_helpers();
    test_net01_symmetry_and_live_tier();
    test_net03_bundle_and_apply_queue_caps();
    test_e1_save_line_keys_and_own_line_snapshot();
    test_bug2203_campaign_switch_species_line();
    test_bug2204_space_design_publication_with_stored_creature();
    test_bug2165_paced_creation_relay_owner_departure();
    test_bug2245_host_design_not_own_no_livelock();
    if (g_fail) {
        printf("species_tests: %d FAILED\n", g_fail);
        return 1;
    }
    printf("species_tests: all passed\n");
    return 0;
}
