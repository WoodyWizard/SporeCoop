// Portable unit tests for BUG-1557: Rivals per-player Tribe/Civ consequence cards,
// Space philosophy recalculation, specialty mappings, and backwards-compatible store persistence.
// Built and run on Linux under ASan + UBSan via `make unit-cpp`.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "history_logic.h"
#include "lifecycle.h"
#include "wire/history.h"
#include "world_name.h"

static int g_fails = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            g_fails++;                                                                   \
        }                                                                                \
    } while (0)

using namespace history;

static const uint32_t kCarn = 0xCFB01B93u;
static const uint32_t kHerb = 0xA8EC6F99u;
static const uint32_t kCreatAggr = 0x17E5EF84u;
static const uint32_t kCreatSoc = 0xFD159D91u;
static const uint32_t kWarrior = 0xD9C806E4u;
static const uint32_t kShaman = 0xCF6C2AB4u;
static const uint32_t kZealot = 0x2B35F523u;
static const uint32_t kDiplomat = 0xB436C0BCu;

static void test_tribe_card_for()
{
    printf("tribe_card_for: Spore ally/conquer ratios\n");
    CHECK(tribe_card_for(0, 0) == 0);
    CHECK(tribe_card_for(1, 0) == kTribeFriendly);
    CHECK(tribe_card_for(5, 0) == kTribeFriendly);
    CHECK(tribe_card_for(2, 1) == kTribeFriendly);
    CHECK(tribe_card_for(4, 2) == kTribeFriendly);
    CHECK(tribe_card_for(0, 1) == kTribeAggressive);
    CHECK(tribe_card_for(0, 4) == kTribeAggressive);
    CHECK(tribe_card_for(1, 2) == kTribeAggressive);
    CHECK(tribe_card_for(2, 4) == kTribeAggressive);
    CHECK(tribe_card_for(1, 1) == kTribeIndustrious);
    CHECK(tribe_card_for(2, 2) == kTribeIndustrious);
    CHECK(tribe_card_for(3, 2) == kTribeIndustrious);
    CHECK(tribe_card_for(2, 3) == kTribeIndustrious);
}

static void test_civ_card_for()
{
    printf("civ_card_for: tallies, start_spec fallback, and tie-breakers\n");
    // No tallies: start_spec decides, else 0
    CHECK(civ_card_for(0, 0, 0, kCivSpecNone) == 0);
    CHECK(civ_card_for(0, 0, 0, 4) == 0);
    CHECK(civ_card_for(0, 0, 0, kCivSpecMilitary) == kCivMilitary);
    CHECK(civ_card_for(0, 0, 0, kCivSpecEconomic) == kCivEconomic);
    CHECK(civ_card_for(0, 0, 0, kCivSpecReligious) == kCivReligious);

    // Clear winner beats start_spec
    CHECK(civ_card_for(3, 1, 0, kCivSpecReligious) == kCivMilitary);
    CHECK(civ_card_for(1, 4, 2, kCivSpecMilitary) == kCivEconomic);
    CHECK(civ_card_for(1, 2, 5, kCivSpecEconomic) == kCivReligious);

    // Ties where start_spec IS tied for max: start_spec wins
    CHECK(civ_card_for(2, 2, 0, kCivSpecEconomic) == kCivEconomic);
    CHECK(civ_card_for(2, 0, 2, kCivSpecReligious) == kCivReligious);
    CHECK(civ_card_for(0, 3, 3, kCivSpecReligious) == kCivReligious);
    CHECK(civ_card_for(2, 2, 2, kCivSpecEconomic) == kCivEconomic);
    CHECK(civ_card_for(2, 2, 2, kCivSpecReligious) == kCivReligious);

    // Ties where start_spec is NOT tied for max (or 0): deterministic mil > eco > rel
    CHECK(civ_card_for(2, 2, 0, kCivSpecReligious) == kCivMilitary);
    CHECK(civ_card_for(2, 2, 0, kCivSpecNone) == kCivMilitary);
    CHECK(civ_card_for(1, 3, 3, kCivSpecMilitary) == kCivEconomic);
    CHECK(civ_card_for(0, 2, 2, kCivSpecNone) == kCivEconomic);
}

static void test_specialty_mappings()
{
    printf("civ_spec_for_tribe_card and native Spore cCity specialty conversions\n");
    CHECK(civ_spec_for_tribe_card(kTribeAggressive) == 0);  // Military
    CHECK(civ_spec_for_tribe_card(kTribeIndustrious) == 1); // Economic
    CHECK(civ_spec_for_tribe_card(kTribeFriendly) == 2);    // Religious
    CHECK(civ_spec_for_tribe_card(0) == -1);
    CHECK(civ_spec_for_tribe_card(kCarn) == -1);

    // Spore native cCity +0x540 / +0x29C: 0=Military, 1=Religious, 2=Economic
    CHECK(native_city_spec_to_history(0) == kCivSpecMilitary);
    CHECK(native_city_spec_to_history(1) == kCivSpecReligious);
    CHECK(native_city_spec_to_history(2) == kCivSpecEconomic);
    CHECK(native_city_spec_to_history(-1) == kCivSpecNone);
    CHECK(native_city_spec_to_history(3) == kCivSpecNone);

    CHECK(history_spec_to_native_city(kCivSpecMilitary) == 0);
    CHECK(history_spec_to_native_city(kCivSpecReligious) == 1);
    CHECK(history_spec_to_native_city(kCivSpecEconomic) == 2);
    CHECK(history_spec_to_native_city(kCivSpecNone) == -1);
    CHECK(history_spec_to_native_city(9) == -1);

    // Round-trip: Tribe Friendly -> civ_spec 2 (Rel) -> history 3 (Rel) -> native 1 (Rel) -> history 3 (Rel)
    int pref = civ_spec_for_tribe_card(kTribeFriendly);
    int native = history_spec_to_native_city((uint8_t)(pref + 1));
    CHECK(native == 1 && native_city_spec_to_history(native) == kCivSpecReligious);

    pref = civ_spec_for_tribe_card(kTribeIndustrious);
    native = history_spec_to_native_city((uint8_t)(pref + 1));
    CHECK(native == 2 && native_city_spec_to_history(native) == kCivSpecEconomic);

    pref = civ_spec_for_tribe_card(kTribeAggressive);
    native = history_spec_to_native_city((uint8_t)(pref + 1));
    CHECK(native == 0 && native_city_spec_to_history(native) == kCivSpecMilitary);
}

static void test_record_tallies_and_update()
{
    printf("update(): own_tribe/own_civ on vs off, Space archetype recalculation\n");
    const uint32_t host_space[kStages] = {kCarn, kCreatAggr, kTribeAggressive, kCivMilitary, kWarrior};
    Record r = seed(host_space, 0.f, 0.f);
    CHECK(!r.has_tribe_own() && !r.has_civ_own() && !r.has_rivals_ext());

    // Record divergent guest Tribe (Friendly) and Civ (Religious) outcomes
    CHECK(add_tribe_outcome(r, true));
    CHECK(add_tribe_outcome(r, true));
    CHECK(set_civ_start(r, kCivSpecReligious));
    CHECK(!set_civ_start(r, kCivSpecNone) && !set_civ_start(r, 9));
    CHECK(add_civ_outcome(r, kCivSpecReligious));
    CHECK(add_civ_outcome(r, kCivSpecReligious));
    CHECK(!add_civ_outcome(r, 0) && !add_civ_outcome(r, 4));
    CHECK(r.has_tribe_own() && r.has_civ_own() && r.has_rivals_ext());

    auto decide_fn = [](int st, const Record& x) -> uint32_t {
        if (st == kTribe)
            return tribe_card_for(x.tribe_allied, x.tribe_conquered);
        if (st == kCiv)
            return civ_card_for(x.civ_military, x.civ_economic, x.civ_religious, x.civ_start_spec);
        if (st == kSpace) {
            if (x.cards[kTribe] == kTribeFriendly && x.cards[kCiv] == kCivReligious)
                return kZealot;
            if (x.cards[kTribe] == kTribeIndustrious && x.cards[kCiv] == kCivEconomic)
                return kDiplomat;
            return kWarrior;
        }
        return 0;
    };

    // With own_tribe=false, own_civ=false (SPORE_FIX_OFF=rivals.own_history / Together): cards stay host's
    unsigned ch_off = update(r, host_space, decide_fn, false, false);
    CHECK(ch_off == 0);
    CHECK(r.cards[kTribe] == kTribeAggressive && r.cards[kCiv] == kCivMilitary && r.cards[kSpace] == kWarrior);

    // With own_tribe=true, own_civ=true (BUG-1557 ON): Tribe, Civ AND Space all diverge from host
    unsigned ch_on = update(r, host_space, decide_fn, true, true);
    CHECK(ch_on == ((1u << kTribe) | (1u << kCiv) | (1u << kSpace)));
    CHECK(r.cards[kTribe] == kTribeFriendly);
    CHECK(r.cards[kCiv] == kCivReligious);
    CHECK(r.cards[kSpace] == kZealot);

    // Second pass with no new tallies: no changes
    CHECK(update(r, host_space, decide_fn, true, true) == 0);

    // Further outcomes shift guest's Tribe to Industrious and Civ to Economic -> Space recomputes again
    add_tribe_outcome(r, false);
    add_tribe_outcome(r, false); // 2 allied, 2 conquered -> Industrious
    add_civ_outcome(r, kCivSpecEconomic);
    add_civ_outcome(r, kCivSpecEconomic);
    add_civ_outcome(r, kCivSpecEconomic); // eco=3 > rel=2 -> Economic
    unsigned ch_shift = update(r, host_space, decide_fn, true, true);
    CHECK(ch_shift == ((1u << kTribe) | (1u << kCiv) | (1u << kSpace)));
    CHECK(r.cards[kTribe] == kTribeIndustrious);
    CHECK(r.cards[kCiv] == kCivEconomic);
    CHECK(r.cards[kSpace] == kDiplomat);

    // Stage not yet completed on host: guest's Tribe/Civ cards stay 0 until host finishes stage
    const uint32_t host_in_tribe[kStages] = {kCarn, kCreatAggr, 0, 0, 0};
    Record rt = seed(host_in_tribe, 0.f, 0.f);
    add_tribe_outcome(rt, true);
    CHECK(update(rt, host_in_tribe, decide_fn, true, true) == 0);
    CHECK(rt.cards[kTribe] == 0 && rt.cards[kCiv] == 0 && rt.cards[kSpace] == 0);

    const uint32_t host_done_tribe[kStages] = {kCarn, kCreatAggr, kTribeAggressive, 0, 0};
    unsigned ch_t = update(rt, host_done_tribe, decide_fn, true, true);
    CHECK(ch_t == (1u << kTribe) && rt.cards[kTribe] == kTribeFriendly);

    // Empty tallies with own_tribe=true: falls back to host's card if guest has no card yet
    Record empty_g = seed(host_in_tribe, 0.f, 0.f);
    CHECK(update(empty_g, host_done_tribe, decide_fn, true, true) == (1u << kTribe));
    CHECK(empty_g.cards[kTribe] == kTribeAggressive);

    // Flipping own_tribe/own_civ back OFF reverts Tribe and Civ to host's
    unsigned ch_revert = update(r, host_space, decide_fn, false, false);
    CHECK((ch_revert & (1u << kTribe)) != 0 && (ch_revert & (1u << kCiv)) != 0);
    CHECK(r.cards[kTribe] == kTribeAggressive && r.cards[kCiv] == kCivMilitary);
}

static void test_codec_and_store_compat()
{
    printf("encode/decode: 32-byte v1 legacy + 43-byte extended Rivals payload\n");
    // Legacy v1 (no Rivals tallies): exact 32 bytes
    Record v1;
    v1.cards[kCell] = kHerb;
    v1.cards[kCreature] = kCreatSoc;
    v1.cards[kTribe] = kTribeFriendly;
    v1.cards[kCiv] = kCivReligious;
    v1.cards[kSpace] = kShaman;
    v1.social = 123.5f;
    v1.combat = 12.25f;
    v1.cell_own = kHerb;

    auto b32 = encode(v1);
    CHECK(b32.size() == 32);
    Record dec1;
    CHECK(decode(b32, dec1) && dec1 == v1);

    // Extended v1 (with Rivals Tribe/Civ tallies): exact 43 bytes
    Record ext = v1;
    ext.tribe_allied = 3;
    ext.tribe_conquered = 1;
    ext.civ_military = 1;
    ext.civ_economic = 2;
    ext.civ_religious = 4;
    ext.civ_start_spec = kCivSpecReligious;
    auto b43 = encode(ext);
    CHECK(b43.size() == 43);
    Record dec2;
    CHECK(decode(b43, dec2) && dec2 == ext);

    // Reject truncated, overlong, or invalid civ_start_spec payloads
    auto bad_short = b43;
    bad_short.pop_back();
    CHECK(bad_short.size() == 42 && !decode(bad_short, dec2));

    auto bad_33 = b32;
    bad_33.push_back(0);
    CHECK(bad_33.size() == 33 && !decode(bad_33, dec2));

    auto bad_long = b43;
    bad_long.push_back(0);
    CHECK(bad_long.size() == 44 && !decode(bad_long, dec2));

    auto bad_spec = b43;
    bad_spec.back() = 4; // invalid civ_start_spec > 3
    CHECK(!decode(bad_spec, dec2));

    // Book::load handles mixed legacy (32B) and extended (43B) records in the same world store
    pstore::Store st;
    st.reset("game1/rivals.spo");
    st.put("s:0000000000000001", "Legacy", kStoreFeature, kStoreVersion, b32, 100);
    st.put("s:0000000000000002", "Rival", kStoreFeature, kStoreVersion, b43, 100);
    Book book;
    CHECK(book.load(st, "game1/rivals.spo") == 2);
    CHECK(book.recs["s:0000000000000001"] == v1);
    CHECK(book.recs["s:0000000000000002"] == ext);
}

static void test_starting_path_picker()
{
    StartingPathPicker picker;
    int sent = 0;
    uint32_t picked[4] = {};
    auto send = [&](const uint32_t* cards) {
        ++sent;
        std::memcpy(picked, cards, sizeof picked);
        return true;
    };
    // The initial Change / Next click must never spend the one-time choice.
    picker.click(kCell, 0, send);
    CHECK(sent == 0 && picker.stage == kCell);
    picker.click(kCreature, kCreatureMixed, send); // stale button
    picker.click(kCell, kTribeFriendly, send);     // wrong card
    CHECK(sent == 0);
    picker.click(kCell, kCellHerbivore, send);
    CHECK(sent == 1 && picked[kCell] == kCellHerbivore && picker.stage == -1);
    picker.click(kCell, kCellCarnivore, send); // double click
    CHECK(sent == 1);
    picker.click(kSpace, 0, send);
    CHECK(sent == 1 && picker.stage == kSpace);
    picker.click(kSpace, kSpaceWanderer, send);
    CHECK(sent == 2 && !picked[0] && !picked[1] && !picked[2] && !picked[3]);
    picker.click(kSpace, 0, send);
    picker.click(kSpace, kSpaceTrader, send);
    CHECK(sent == 3 && picked[kCiv] == kCivEconomic && picked[kTribe] == kTribeIndustrious);
}

// Retail SpaceArchetype_FromTraits rows 0x13F4084 and 0x13F40A4.
static uint32_t retail_example(const uint32_t* cards)
{
    if (!cards[kCell] && cards[kCreature] == kCreatureAggressive && cards[kTribe] == kTribeIndustrious &&
        cards[kCiv] == kCivEconomic)
        return kSpaceScientist;
    if (cards[kCell] == kCellHerbivore && cards[kTribe] == kTribeIndustrious && cards[kCiv] == kCivEconomic) {
        if (cards[kCreature] == kCreatureSocial)
            return kSpaceDiplomat;
        if (cards[kCreature] == kCreatureAggressive)
            return kSpaceBard;
    }
    for (auto& p : kPhilosophies)
        if (std::memcmp(cards, p.cards, sizeof p.cards) == 0)
            return p.space_card;
    return 0;
}

static void test_locked_philosophy()
{
    const uint32_t host[kStages] = {0, 0, 0, 0, kSpaceWanderer};
    Record locked = seed(host, 0, 0);
    const uint32_t herb[4] = {kCellHerbivore};
    CHECK(apply_midgame_pick(locked, host, herb, kSpace) != 0 && locked.picked_mask == 1);
    const auto choices = philosophy_choices(locked.cards, locked.picked_mask, retail_example);
    CHECK(philosophy_choices(host, 0, retail_example).size() == kPhilosophyCount);
    CHECK(!choices.empty() && philosophy_choices(host, 15, retail_example).empty());
    for (const auto& choice : choices) {
        CHECK(choice.space_card != kSpaceBard && choice.space_card != kSpaceScientist);
        Record r = locked;
        StartingPathPicker picker{kSpace};
        bool accepted = false;
        picker.click(kSpace, choice.space_card, [&](const uint32_t* cards) {
            apply_midgame_pick(r, host, cards, kSpace, &accepted, retail_example);
        }, choice.cards.data());
        CHECK(accepted && r.picked_mask == 15 && r.cards[kCell] == kCellHerbivore);
        CHECK(retail_example(r.cards) == choice.space_card);
    }
    // No matching preset. Only the merged card set may be offered and sent.
    const uint32_t fixed[kStages] = {kCellHerbivore, kCreatureAggressive, kTribeIndustrious, 0};
    auto fallback = philosophy_choices(fixed, 7, [](const uint32_t* c) -> uint32_t {
        return c[kCiv] == kCivMilitary ? kSpaceBard : 0;
    });
    CHECK(fallback.size() == 1 && fallback.front().space_card == kSpaceBard &&
          fallback.front().cards[kCell] == kCellHerbivore && fallback.front().cards[kCiv] == kCivMilitary);
    for (auto requested : {kSpaceBard, kSpaceScientist}) {
        Record r = locked;
        bool accepted = false;
        StartingPathPicker picker;
        picker.stage = kSpace;
        picker.click(kSpace, requested, [&](const uint32_t* cards) {
            apply_midgame_pick(r, host, cards, kSpace, &accepted, retail_example);
        });
        CHECK(!accepted && r == locked);
        CHECK(r.picked_mask == 1);
        const auto* preset = find_philosophy_by_card(requested);
        CHECK(!apply_midgame_pick(r, host, preset->cards, kSpace, &accepted) && !accepted);
        CHECK(!compatible_philosophy(preset->cards, locked.cards, 1, retail_example));
    }
}

static void test_pending_philosophy()
{
    // The guest has sent Herbivore but its current K_RECORD still has a blank Cell.
    const uint32_t fresh[kStages] = {0, 0, 0, 0, kSpaceWanderer};
    const uint32_t herb[4] = {kCellHerbivore};
    Record host = seed(fresh, 0, 0);
    bool accepted = false;
    apply_midgame_pick(host, fresh, herb, kSpace, &accepted, retail_example);
    CHECK(accepted && host.picked_mask == 1 && host.cards[kCell] == kCellHerbivore);
    const auto pending = philosophy_choices(fresh, guest_pick_locks(1, wire::history::kFlagOwn), retail_example);
    CHECK(pending.empty());
    CHECK(guest_pick_locks(1, wire::history::kFlagOwn | 0x10) == 1);

    // Even an old client sending the stale preview must not lock in Bard for Scientist.
    const uint32_t stale[4] = {0, kCreatureAggressive, kTribeIndustrious, kCivEconomic};
    const uint32_t merged[4] = {kCellHerbivore, kCreatureAggressive, kTribeIndustrious, kCivEconomic};
    CHECK(retail_example(stale) == kSpaceScientist && retail_example(merged) == kSpaceBard);
    const Record before = host;
    StartingPathPicker picker{kSpace};
    picker.click(kSpace, kSpaceScientist, [&](const uint32_t* cards) {
        apply_midgame_pick(host, fresh, cards, kSpace, &accepted, retail_example);
    }, stale);
    CHECK(!accepted && host == before);

    // A confirmed blank Cell really does produce Scientist with these three cards.
    Record blank = seed(fresh, 0, 0);
    blank.picked_mask = 1;
    CHECK(apply_midgame_pick(blank, fresh, stale, kSpace, &accepted, retail_example) != 0);
    CHECK(accepted && blank.picked_mask == 15 && retail_example(blank.cards) == kSpaceScientist);
}

static void test_saved_philosophy()
{
    // A mission changed the fifth card without changing any prior-stage cards.
    const uint32_t saved[kStages] = {kCellCarnivore, kCreatureAggressive, kTribeAggressive, kCivMilitary, kSpaceShaman};
    const auto choices = philosophy_choices(saved, 0, retail_example);
    CHECK(std::none_of(choices.begin(), choices.end(), [](const auto& c) { return c.space_card == kSpaceWarrior; }));
    CHECK(std::any_of(choices.begin(), choices.end(), [](const auto& c) { return c.space_card == kSpaceShaman; }));
    Record host = seed(saved, 0, 0);
    const Record before = host;
    bool accepted = false;
    const auto* warrior = find_philosophy_by_card(kSpaceWarrior);
    CHECK(!compatible_philosophy(warrior->cards, saved, 0, retail_example));
    CHECK(!apply_midgame_pick(host, saved, warrior->cards, kSpace, &accepted, retail_example));
    CHECK(!accepted && host == before && host.picked_mask == 0);

    // An explicit Wanderer pick clears a saved Shaman even on an already blank path.
    const uint32_t blank[kStages] = {0, 0, 0, 0, kSpaceShaman};
    const auto fresh = philosophy_choices(blank, 0, retail_example);
    CHECK(std::any_of(fresh.begin(), fresh.end(), [](const auto& c) { return c.space_card == kSpaceWanderer; }));
    const auto* wanderer = find_philosophy("wanderer");
    CHECK(compatible_philosophy(wanderer->cards, blank, 0, retail_example));
    CHECK(compatible_philosophy(wanderer->cards, blank, 0, nullptr));
    host = seed(blank, 0, 0);
    CHECK(host.picked_mask == 0);
    CHECK(apply_midgame_pick(host, blank, wanderer->cards, kSpace, &accepted, retail_example) == (1u << kSpace));
    CHECK(accepted && host.picked_mask == 15 && !host.cards[kSpace] && retail_example(host.cards) == kSpaceWanderer);
    CHECK(!apply_midgame_pick(host, blank, wanderer->cards, kSpace, &accepted, retail_example) && !accepted);
}

static void test_midgame_philosophy_presets()
{
    printf("midgame_pick: all 10 philosophy presets, parsers, labels, and card cycler\n");
    std::set<std::string> keys;
    std::set<uint32_t> space_cards;
    for (int i = 0; i < kPhilosophyCount; i++) {
        const auto& p = kPhilosophies[i];
        CHECK(p.key && p.label_en && p.label_ru);
        CHECK(keys.insert(p.key).second);
        CHECK(valid_card(kSpace, p.space_card));
        CHECK(space_cards.insert(p.space_card).second);
        CHECK(archetype_index(p.space_card) >= 9 && archetype_index(p.space_card) <= 18);
        CHECK(find_philosophy(p.key) == &p);
        CHECK(find_philosophy_by_card(p.space_card) == &p);
        CHECK(philosophy_index_of(p.space_card) == i);
        if (std::string(p.key) == "wanderer") {
            for (int s = 0; s < 4; s++)
                CHECK(p.cards[s] == 0);
        } else {
            for (int s = 0; s < 4; s++)
                CHECK(valid_card(s, p.cards[s]));
        }
    }
    CHECK(keys.size() == 10 && space_cards.size() == 10);
    // Case-insensitive lookup and unknown rejection
    CHECK(find_philosophy("ZEALOT") && find_philosophy("ZEALOT")->space_card == kSpaceZealot);
    CHECK(find_philosophy("Scientist") && find_philosophy("Scientist")->space_card == kSpaceScientist);
    CHECK(find_philosophy("unknown") == nullptr);
    CHECK(find_philosophy_by_card(0) == nullptr && philosophy_index_of(0) == -1);

    // Stage/card parsers and labels
    CHECK(parse_stage_name("cell") == kCell && parse_stage_name("Creature") == kCreature);
    CHECK(parse_stage_name("tribe") == kTribe && parse_stage_name("civ") == kCiv);
    CHECK(parse_stage_name("space") == -1 && parse_stage_name("foo") == -1);
    CHECK(parse_card_name(kCell, "herbivore") == kCellHerbivore && parse_card_name(kCell, "omni") == kCellOmnivore);
    CHECK(parse_card_name(kCreature, "predator") == kCreatureAggressive && parse_card_name(kCreature, "social") == kCreatureSocial);
    CHECK(parse_card_name(kTribe, "friendly") == kTribeFriendly && parse_card_name(kTribe, "industrious") == kTribeIndustrious);
    CHECK(parse_card_name(kCiv, "religious") == kCivReligious && parse_card_name(kCiv, "eco") == kCivEconomic);
    CHECK(parse_card_name(kCiv, "bogus") == 0);
    CHECK(std::string(card_label(kSpace, kSpaceZealot, false)) == "Zealot");
    CHECK(std::string(card_label(kCell, 0, false)) == "None");

    // next_stage_card cycles through all 3 valid cards of each stage 0..3
    for (int st = 0; st < 4; st++) {
        uint32_t c0 = next_stage_card(st, 0);
        uint32_t c1 = next_stage_card(st, c0);
        uint32_t c2 = next_stage_card(st, c1);
        uint32_t c3 = next_stage_card(st, c2);
        CHECK(valid_card(st, c0) && valid_card(st, c1) && valid_card(st, c2));
        CHECK(c0 != c1 && c1 != c2 && c0 != c2 && c3 == c0);
    }
    CHECK(next_stage_card(kSpace, kSpaceWarrior) == 0);
}

static void test_midgame_pick_rules_and_update()
{
    printf("apply_midgame_pick & update(): validation, anti-forge, Space recompute, Wanderer, reload\n");
    const uint32_t host_space[kStages] = {kCellCarnivore, kCreatureAggressive, kTribeAggressive, kCivMilitary, kSpaceWarrior};
    Record r = seed(host_space, 0.f, 0.f);
    CHECK(!r.has_picked_custom() && !r.has_ext());

    // Invalid card ID rejects the entire pick without mutating r
    const uint32_t bad_pick[4] = {kCellHerbivore, 0xDEADBEEFu, kTribeFriendly, kCivReligious};
    bool acc = true;
    CHECK(apply_midgame_pick(r, host_space, bad_pick, kSpace, &acc) == 0 && !acc);
    CHECK(r.cards[kCell] == kCellCarnivore && r.picked_mask == 0);

    // Pick Zealot philosophy in Space: updates Tribe/Civ and clears Space for recomputation
    const PhilosophyPreset* zealot = find_philosophy("zealot");
    CHECK(zealot != nullptr);
    unsigned ch = apply_midgame_pick(r, host_space, zealot->cards, kSpace, &acc);
    CHECK(acc && ch == ((1u << kTribe) | (1u << kCiv) | (1u << kSpace)));
    CHECK(r.cards[kCell] == kCellCarnivore && r.cards[kCreature] == kCreatureAggressive);
    CHECK(r.cards[kTribe] == kTribeFriendly && r.cards[kCiv] == kCivReligious);
    CHECK(r.cards[kSpace] == 0 && r.picked_mask == 0x0Fu && r.has_picked_custom());

    auto decide_space = [](int st, const Record& x) -> uint32_t {
        if (st == kSpace) {
            for (const auto& p : kPhilosophies)
                if (memcmp(x.cards, p.cards, sizeof p.cards) == 0)
                    return p.space_card;
            return kSpaceWarrior;
        }
        return 0;
    };

    // update() in Together mode (own_tribe=false, own_civ=false) MUST preserve guest's picked cards and compute Zealot!
    unsigned ch_u1 = update(r, host_space, decide_space, false, false, kSpace, true);
    CHECK(ch_u1 == (1u << kSpace) && r.cards[kSpace] == kSpaceZealot);
    CHECK(r.cards[kTribe] == kTribeFriendly && r.cards[kCiv] == kCivReligious);
    // Steady state: no further changes on repeat ticks
    CHECK(update(r, host_space, decide_space, false, false, kSpace, true) == 0);
    CHECK(update(r, host_space, decide_space, true, true, kSpace, true) == 0);

    // GD-40 (BUG-1817): once picked, re-picking already-locked stages (including Wanderer) is rejected!
    const PhilosophyPreset* wanderer = find_philosophy("wanderer");
    CHECK(wanderer != nullptr);
    CHECK(apply_midgame_pick(r, host_space, wanderer->cards, kSpace, &acc) == 0 && !acc);
    CHECK(r.cards[kSpace] == kSpaceZealot && r.cards[kTribe] == kTribeFriendly && r.cards[kCiv] == kCivReligious);

    // Pick Wanderer (all zero) on a fresh unpicked Space record: clears cards[0..3] to 0, recomputes kSpaceWanderer, locks once
    Record rw = seed(host_space, 0.f, 0.f);
    unsigned ch_w = apply_midgame_pick(rw, host_space, wanderer->cards, kSpace, &acc);
    CHECK(acc && ch_w == 0x1Fu && rw.cards[0] == 0 && rw.cards[1] == 0 && rw.cards[2] == 0 && rw.cards[3] == 0 && rw.cards[4] == 0);
    CHECK(update(rw, host_space, decide_space, false, false, kSpace, true) == (1u << kSpace));
    CHECK(rw.cards[kSpace] == kSpaceWanderer && rw.cards[0] == 0 && rw.cards[3] == 0);
    CHECK(update(rw, host_space, decide_space, false, false, kSpace, true) == 0);
    // Second pick after Wanderer lock is rejected
    CHECK(apply_midgame_pick(rw, host_space, zealot->cards, kSpace, &acc) == 0 && !acc);

    // GD-40: genuinely earned prior stages (cell_own, Creature progress, Tribe/Civ tallies) cannot be overwritten!
    Record rearn = seed(host_space, 0.f, 0.f);
    rearn.cell_own = kCellHerbivore;
    rearn.cards[kCell] = kCellHerbivore;
    rearn.social = 25.0f; // played Creature
    rearn.tribe_allied = 2; // played Tribe
    // Only Civ was missed -> only Civ is pickable!
    CHECK(!stage_pickable(rearn, host_space, kCell, kSpace));
    CHECK(!stage_pickable(rearn, host_space, kCreature, kSpace));
    CHECK(!stage_pickable(rearn, host_space, kTribe, kSpace));
    CHECK(stage_pickable(rearn, host_space, kCiv, kSpace));
    const uint32_t mixed_try[4] = {kCellCarnivore, kCreatureAggressive, kTribeAggressive, kCivEconomic};
    unsigned ch_e = apply_midgame_pick(rearn, host_space, mixed_try, kSpace, &acc);
    CHECK(acc && ch_e == ((1u << kCiv) | (1u << kSpace)));
    CHECK(rearn.cards[kCell] == kCellHerbivore && rearn.cards[kCiv] == kCivEconomic && rearn.picked_mask == (1u << kCiv));
    // Re-picking Civ is now locked too
    CHECK(!stage_pickable(rearn, host_space, kCiv, kSpace));
    CHECK(apply_midgame_pick(rearn, host_space, mixed_try, kSpace, &acc) == 0 && !acc);

    // BUG-1888: live changes only advance the previously applied index, never re-grant tools.
    CHECK(follow_archetype(kSpaceZealot, kSpaceZealot, 12, kSpaceShaman));
    CHECK(follow_archetype(kSpaceZealot, kSpaceZealot, 14, kSpaceShaman));
    CHECK(!follow_archetype(kSpaceZealot, kSpaceZealot, 9, kSpaceShaman));
    CHECK(!follow_archetype(kSpaceZealot, kSpaceShaman, 12, kSpaceShaman));
    CHECK(!follow_archetype(kSpaceZealot, kSpaceZealot, 14, kSpaceZealot));
    CHECK(!follow_archetype(kSpaceZealot, kSpaceZealot, -1, 0));
    CHECK(!follow_archetype(0, 0, 12, kSpaceShaman));

    // GD-40: SpaceGame_SetArchetype runs AT MOST ONCE per campaign (any non-zero applied blocks further calls)
    CHECK(archetype_due(kSpaceZealot, kSpaceZealot, 9, 0));
    CHECK(!archetype_due(kSpaceZealot, kSpaceZealot, 9, kSpaceShaman));
    CHECK(!archetype_due(kSpaceZealot, kSpaceZealot, 9, kSpaceZealot));

    // Fresh Space start where host has {0, 0, 0, 0, kSpaceWanderer}: guest can still pick Shaman!
    const uint32_t host_fresh_space[kStages] = {0, 0, 0, 0, kSpaceWanderer};
    Record rf = seed(host_fresh_space, 0.f, 0.f);
    const PhilosophyPreset* shaman = find_philosophy("shaman");
    CHECK(apply_midgame_pick(rf, host_fresh_space, shaman->cards, kSpace, &acc) == 0x1Fu && acc);
    CHECK(update(rf, host_fresh_space, decide_space, false, false, kSpace, true) == (1u << kSpace));
    CHECK(rf.cards[kSpace] == kSpaceShaman && rf.cards[kCell] == kCellHerbivore && rf.cards[kCiv] == kCivReligious);

    // Bug #3: should_apply_space_archetype() applies SetArchetype at most once per campaign/world.
    // Case 1: first Space entry with picked_mask==0 and own != host_arch applies once; delayed pick does NOT re-apply.
    CHECK(should_apply_space_archetype(kSpaceShaman, kSpaceShaman, 9, 0, false, false, 0, false));
    // After first apply (applied_once=true, applied=kSpaceShaman, idx=12), delayed pick (allow_picked=true) MUST be blocked!
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 12, kSpaceShaman, true, true, 0x0Fu, false));
    // Even if only applied_once or only applied!=0 or only picked_arch_applied is set, allow_picked MUST NOT re-trigger:
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 12, 0, true, true, 0x0Fu, false));
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 12, kSpaceShaman, false, true, 0x0Fu, false));
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 9, 0, false, true, 0x0Fu, true));
    // Meanwhile follow_archetype() still updates cEmpire +0x58 cleanly without calling SetArchetype:
    CHECK(follow_archetype(kSpaceZealot, kSpaceZealot, 12, kSpaceShaman));

    // Case 2: Space entry where own == host_arch (idx=9 -> Warrior): SetArchetype not yet run; mid-game Space pick
    // changes own to Zealot and applies SetArchetype ONCE, then blocks any subsequent change.
    CHECK(!should_apply_space_archetype(kSpaceWarrior, kSpaceWarrior, 9, 0, false, false, 0, false));
    CHECK(should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 9, 0, false, true, 0x0Fu, false));
    CHECK(!should_apply_space_archetype(kSpaceDiplomat, kSpaceDiplomat, 14, kSpaceZealot, true, true, 0x0Fu, true));
    CHECK(follow_archetype(kSpaceDiplomat, kSpaceDiplomat, 14, kSpaceZealot));

    // Case 3: pick_cards() BEFORE Space entry (picked_mask != 0, applied_once == false): applies once on Space entry.
    CHECK(should_apply_space_archetype(kSpaceZealot, kSpaceZealot, 9, 0, false, false, 0x05u, false));
    // Invalid empire index or mismatched cplayer_space never applies:
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceZealot, -1, 0, false, false, 0, false));
    CHECK(!should_apply_space_archetype(kSpaceZealot, kSpaceWarrior, 9, 0, false, false, 0, false));

    // Anti-forging in Creature stage: ONLY Cell (stage 0) is eligible; Creature/Tribe/Civ are ignored!
    const uint32_t host_creature[kStages] = {kCellCarnivore, 0, 0, 0, 0};
    Record rc = seed(host_creature, 0.f, 0.f);
    const uint32_t forge_try[4] = {kCellOmnivore, kCreatureSocial, kTribeFriendly, kCivReligious};
    unsigned ch_c = apply_midgame_pick(rc, host_creature, forge_try, kCreature, &acc);
    CHECK(acc && ch_c == (1u << kCell));
    CHECK(rc.cards[kCell] == kCellOmnivore && rc.cards[kCreature] == 0 && rc.cards[kTribe] == 0 && rc.cards[kCiv] == 0);
    CHECK(rc.picked_mask == (1u << kCell));

    // Trying to pick ONLY future stages in Creature is rejected
    const uint32_t future_only[4] = {0, kCreatureSocial, kTribeFriendly, 0};
    CHECK(apply_midgame_pick(rc, host_creature, future_only, kCreature, &acc) == 0 && !acc);

    // Wanderer (all-zero) is rejected before Space
    CHECK(apply_midgame_pick(rc, host_creature, wanderer->cards, kCreature, &acc) == 0 && !acc);

    // In Cell stage: NO stage can be picked
    const uint32_t host_cell[kStages] = {0, 0, 0, 0, 0};
    Record rcell = seed(host_cell, 0.f, 0.f);
    CHECK(apply_midgame_pick(rcell, host_cell, forge_try, kCell, &acc) == 0 && !acc);

    // Reloading an earlier save (e.g. Creature) clears picked stages that are no longer past
    unsigned ch_reload = update(rf, host_creature, decide_space, false, false, kCreature, true);
    CHECK((ch_reload & ((1u << kCreature) | (1u << kTribe) | (1u << kCiv) | (1u << kSpace))) != 0);
    CHECK(rf.cards[kCell] == kCellHerbivore && rf.cards[kCreature] == 0 && rf.cards[kTribe] == 0 && rf.cards[kCiv] == 0 && rf.cards[kSpace] == 0);
    CHECK(rf.picked_mask == (1u << kCell));

    // With honor_picked=false (SPORE_FIX_OFF=history.midgame_pick): picked Tribe/Civ revert to host in Together mode
    Record r_off = seed(host_space, 0.f, 0.f);
    apply_midgame_pick(r_off, host_space, zealot->cards, kSpace, &acc);
    update(r_off, host_space, decide_space, false, false, kSpace, false);
    CHECK(r_off.cards[kTribe] == kTribeAggressive && r_off.cards[kCiv] == kCivMilitary && r_off.cards[kSpace] == kSpaceWarrior);
}

static void test_midgame_persistence_and_wire()
{
    printf("encode/decode with picked_mask and wire::history::Pick codec\n");
    // picked_mask alone (no Rivals tallies) encodes as 43 bytes and round-trips cleanly
    Record rp;
    rp.cards[kCell] = kCellHerbivore;
    rp.cards[kCreature] = kCreatureSocial;
    rp.cards[kTribe] = kTribeFriendly;
    rp.cards[kCiv] = kCivReligious;
    rp.cards[kSpace] = kSpaceShaman;
    rp.picked_mask = 0x0Fu;
    auto b = encode(rp);
    CHECK(b.size() == 43);
    Record dec;
    CHECK(decode(b, dec) && dec == rp && dec.picked_mask == 0x0Fu && dec.civ_start_spec == 0);

    // picked_mask combined with civ_start_spec + Rivals tallies
    rp.tribe_allied = 2;
    rp.civ_religious = 3;
    rp.civ_start_spec = kCivSpecReligious;
    rp.picked_mask = 0x05u; // Cell + Tribe picked
    b = encode(rp);
    CHECK(b.size() == 43 && decode(b, dec) && dec == rp && dec.civ_start_spec == kCivSpecReligious && dec.picked_mask == 0x05u);

    // Invalid spec nibble with valid upper picked_mask nibble is still rejected
    auto bad = b;
    bad.back() = (uint8_t)(0xF0u | 0x04u);
    CHECK(!decode(bad, dec));

    // wire::history::Pick round-trip (exact 16 bytes) and truncated rejection
    wire::history::Pick pk;
    pk.cards[0] = kCellCarnivore;
    pk.cards[1] = kCreatureAggressive;
    pk.cards[2] = kTribeFriendly;
    pk.cards[3] = kCivReligious;
    net::Writer w;
    pk.write(w);
    CHECK(w.data.size() == 16);
    net::Reader rd(w.data.data(), w.data.size());
    wire::history::Pick pk2;
    CHECK(pk2.read(rd) && rd.left() == 0);
    for (int i = 0; i < 4; i++)
        CHECK(pk2.cards[i] == pk.cards[i]);
    net::Reader trunc(w.data.data(), w.data.size() - 1);
    wire::history::Pick pk3;
    CHECK(!pk3.read(trunc));
}

static void test_book_world_isolation()
{
    printf("Book::load cross-world isolation and first-save binding (BUG-1793 GAW-16)\n");
    std::string alice = pstore::stable_key(42, "t:alice");
    std::string bob = pstore::stable_key(42, "t:bob");

    // World A has Alice's history
    pstore::Store sa;
    sa.reset("slotA/WorldA.spo");
    Record ra;
    ra.cards[kCell] = kCellCarnivore;
    ra.cards[kCreature] = kCreatureAggressive;
    ra.combat = 75.f;
    CHECK(sa.put(alice, "Alice", kStoreFeature, kStoreVersion, encode(ra), 100));

    Book book;
    CHECK(book.load(sa, "slotA/WorldA.spo") == 1);
    CHECK(book.world == "slotA/WorldA.spo" && book.recs.count(alice) == 1);

    // Switching to World B (empty store) MUST drop World A's records so saving World B never leaks World A
    pstore::Store sb;
    sb.reset("slotB/WorldB.spo");
    CHECK(book.load(sb, "slotB/WorldB.spo") == 0);
    CHECK(book.world == "slotB/WorldB.spo" && book.recs.empty());

    // Brand-new unsaved world (book.world empty) accumulating Bob's record before first save:
    // binding book.world to the newly opened empty store preserves Bob's record through book.load()
    Book fresh;
    Record rb;
    rb.cards[kCell] = kCellHerbivore;
    rb.social = 40.f;
    fresh.recs[bob] = rb;
    pstore::Store sc;
    sc.reset("slotC/NewWorld.spo");
    fresh.world = "slotC/NewWorld.spo";
    CHECK(fresh.load(sc, "slotC/NewWorld.spo") == 0);
    CHECK(fresh.recs.size() == 1 && fresh.recs.count(bob) == 1 && fresh.recs[bob] == rb);
}

static void test_space_passives_and_disposition_bias()
{
    printf("Space consequence passives [sg+0xC4] 12-bit mapper and GetStageDisposition bias (pass2)\n");
    const uint32_t all12[12] = {
        0x714E0388u, 0xD6B2C7F0u, 0xF0DB6039u, 0x92D11083u,
        0xA7B3DEFAu, 0x0BC14E8Fu, 0xB27471C6u, 0x496D884Fu,
        0xF42BE530u, 0xA08D482Au, 0x46AFF0DCu, 0xCF7F7780u,
    };
    for (int i = 0; i < 12; ++i)
        CHECK(space_passive_bit_for_ability(all12[i]) == (1u << i));
    CHECK(space_passive_bit_for_ability(0u) == 0u);
    CHECK(space_passive_bit_for_ability(0xDEADBEEFu) == 0u);
    CHECK(compute_space_passives_mask(nullptr, 12) == 0u);
    CHECK(compute_space_passives_mask(all12, 0) == 0u);
    CHECK(compute_space_passives_mask(all12, 12) == 0xFFFu);
    const uint32_t subset[4] = {0x714E0388u, 0x92D11083u, 0x714E0388u, 0x12345678u};
    CHECK(compute_space_passives_mask(subset, 4) == (0x001u | 0x008u));

    // GetStageDisposition bias: Cell Carnivore/Herbivore/Omnivore/0 and Creature Aggressive/Social/Mixed/0
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCell], kCellCarnivore, 0, 0.55f) - 0.55f) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCell], kCellHerbivore, 0, 0.55f) + 0.55f) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCell], kCellOmnivore, 0, 0.55f)) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCell], 0, kCreatureAggressive, 0.55f)) < 1e-6f);

    CHECK(std::fabs(stage_disposition_bias(kStageId[kCreature], 0, kCreatureAggressive, 0.55f) - 0.55f) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCreature], 0, kCreatureSocial, 0.55f) + 0.55f) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCreature], 0, kCreatureMixed, 0.55f)) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kCreature], kCellCarnivore, 0, 0.55f)) < 1e-6f);
    CHECK(std::fabs(stage_disposition_bias(kStageId[kTribe], kCellCarnivore, kCreatureAggressive, 0.55f)) < 1e-6f);

    // Audit #316 P2 #2: blank cell_card == 0 must yield neutral (0.0) bias -> kCreatureMixed at (0, 0),
    // NOT Carnivore's +0.55 -> kCreatureAggressive.
    CHECK(creature_card_from_progress(0.f, 0.f, 0u) == kCreatureMixed);
    CHECK(creature_card_from_progress(0.f, 0.f, kCellCarnivore) == kCreatureAggressive);
    CHECK(creature_card_from_progress(0.f, 0.f, kCellHerbivore) == kCreatureSocial);
}

// Exercise production mods/coop/history.cpp guest Cell diet reporting, lifecycle resets, and stage_pick_locked.
namespace history_guest_cell_harness {
namespace net {
using ::net::Reader;
using ::net::Writer;
enum { MSG_PLAYER_HISTORY = 75 };
} // namespace net
namespace modes {
constexpr uint32_t kCell = 0x1654C00, kCreature = 0x1654C01, kTribe = 0x1654C02, kCiv = 0x1654C04,
                   kSpace = 0x1654C05, kLoad = 0x1654C08, kEditor = 0x00DBDBA1, kMenu = 0x2CCD1D2;
static std::string g_world_name = "PlanetA.spo";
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
namespace game {
static uint32_t g_mode = modes::kCell;
static uint32_t mode_id() { return g_mode; }
} // namespace game

namespace history {
using ::history::guest_pick_locks;
using ::history::has_own_stage;
using ::history::kCell;
using ::history::kCellCarnivore;
using ::history::kCellHerbivore;
using ::history::kCellOmnivore;
using ::history::kCiv;
using ::history::kCreature;
using ::history::kSpace;
using ::history::kStages;
using ::history::kTribe;
using ::history::Record;
using ::history::stage_pickable;

struct MockSession {
    std::vector<uint32_t> cell_cards_sent;
    bool fail_send = false;
    bool send_reliable_to(int, int, const net::Writer& w)
    {
        if (fail_send)
            return false;
        net::Reader r(w.data.data(), w.data.size());
        if (r.u8() == wire::history::K_CELL) {
            wire::history::Cell c;
            if (c.read(r))
                cell_cards_sent.push_back(c.card);
        }
        return true;
    }
};
static MockSession g_sess;
static MockSession* S = &g_sess;
static std::map<uint8_t, wire::history::Record> g_sent;
static std::map<uint8_t, double> g_sent_at;
static bool g_is_guest = true, g_own_on = true, g_host_reads = true, g_guest_here = true;
static uint32_t g_live_cell_card = kCellHerbivore;

static bool is_guest() { return g_is_guest; }
static bool own_on() { return g_own_on; }
static bool host_reads_history() { return g_host_reads; }
static bool guest_here(uint32_t) { return g_guest_here; }
static uint32_t own_cell_card() { return game::mode_id() == modes::kCell ? g_live_cell_card : 0u; }
static int stage_index_of(uint32_t m)
{
    if (m == modes::kCell)
        return kCell;
    if (m == modes::kCreature)
        return kCreature;
    if (m == modes::kTribe)
        return kTribe;
    if (m == modes::kCiv)
        return kCiv;
    if (m == modes::kSpace)
        return kSpace;
    return -1;
}
#define LOG(...) ((void)0)
#define HISTORY_GUEST_CELL_ONLY
#include "history.cpp"
#undef HISTORY_GUEST_CELL_ONLY
#undef LOG
} // namespace history
} // namespace history_guest_cell_harness

static void test_bug2181_guest_cell_card_campaign_scope()
{
    printf("BUG-2181: guest Cell diet report campaign scope, Cell->Creature continuity, and duplicate suppression\n");
    using namespace history_guest_cell_harness;
    using namespace history_guest_cell_harness::history;

    auto reset_all = [&] {
        lifecycle::reset_all(true);
        g_sess = {};
        g_is_guest = g_own_on = g_host_reads = g_guest_here = true;
        g_live_cell_card = kCellHerbivore;
        modes::g_world_name = "PlanetA.spo";
        game::g_mode = modes::kCell;
    };

    auto fire_world_change = [&](int8_t from_stage, int8_t to_stage, uint32_t new_mode, const char* new_world) {
        game::g_mode = new_mode;
        modes::g_world_name = new_world;
        lifecycle::Ctx c;
        c.event = lifecycle::kWorldChange;
        c.from_stage = from_stage;
        c.to_stage = to_stage;
        lifecycle::fire(c, true);
    };

    // 1. Control: duplicate report inside A (including across Cell Editor) stays suppressed; diet change sends once.
    reset_all();
    send_cell_card_if_changed(kCellHerbivore);
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1 && g_sess.cell_cards_sent.back() == kCellHerbivore);
    // Editor visit does NOT fire kWorldChange -> still suppressed.
    game::g_mode = modes::kEditor;
    game::g_mode = modes::kCell;
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);
    send_cell_card_if_changed(kCellCarnivore);
    CHECK(g_sess.cell_cards_sent.size() == 2 && g_sess.cell_cards_sent.back() == kCellCarnivore);

    // 2. Regression (different planet B, Creature start + Cell start with identical diet, unchanged connection).
    reset_all();
    uint32_t empty_cards[kStages] = {};
    Record r_empty{};
    wire::history::Record rec_empty{};
    rec_empty.flags = record_flags(r_empty);
    apply_guest_record(rec_empty);
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);

    // Switch A -> B (PlanetB.spo, Creature start, empty guest history on host).
    fire_world_change(kCell, kCreature, modes::kCreature, "PlanetB.spo");
    CHECK(lifecycle::left_entries(lifecycle::kWorld).empty());
    apply_guest_record(rec_empty);
    CHECK(stage_pickable(r_empty, empty_cards, kCell, kCreature));
    CHECK(!stage_pick_locked(kCell));

    // Switch to Cell on PlanetB.spo with the IDENTICAL diet Herbivore -> must emit 1 new report, then suppress dup.
    fire_world_change(kCreature, kCell, modes::kCell, "PlanetB.spo");
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 2 && g_sess.cell_cards_sent.back() == kCellHerbivore);
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 2);

    // 3. Regression (direct lifecycle::reset(kWorld, true) with unchanged planet name / fresh empty record).
    reset_all();
    game::g_mode = modes::kCreature;
    apply_guest_record(rec_empty);
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);
    lifecycle::reset(lifecycle::kWorld, true);
    CHECK(lifecycle::left_entries(lifecycle::kWorld).empty());
    g_mine = {};
    g_mine.flags = record_flags(r_empty);
    g_have = true;
    CHECK(!stage_pick_locked(kCell));
    game::g_mode = modes::kCell;
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 2);

    // 4. Regression (A -> B with the SAME planet name "PlanetA.spo" in another slot, via kLoad + fresh K_RECORD).
    reset_all();
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);
    fire_world_change(kCell, -1, modes::kLoad, "PlanetA.spo");
    fire_world_change(-1, kCreature, modes::kCreature, "PlanetA.spo");
    apply_guest_record(rec_empty); // host of B sends fresh empty record (no earned Cell flag)
    CHECK(!stage_pick_locked(kCell));

    // 5. Control: legitimate same-campaign Cell -> Creature transition in A preserves the Cell report and lock.
    // 5a: direct Cell -> Creature BEFORE updated K_RECORD arrives (still PlanetA.spo).
    reset_all();
    apply_guest_record(rec_empty);
    send_cell_card_if_changed(kCellHerbivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);
    fire_world_change(kCell, kCreature, modes::kCreature, "PlanetA.spo");
    CHECK(lifecycle::left_entries(lifecycle::kWorld).empty());
    CHECK(stage_pick_locked(kCell)); // locked across normal Cell->Creature transition on same planet
    // Once host K_RECORD arrives with kEarnedFlags[kCell] and card=Herbivore, lock stays and card is retained.
    Record r_earned{};
    r_earned.cell_own = kCellHerbivore;
    r_earned.cards[kCell] = kCellHerbivore;
    wire::history::Record rec_earned{};
    rec_earned.flags = record_flags(r_earned);
    rec_earned.cards[kCell] = kCellHerbivore;
    apply_guest_record(rec_earned);
    CHECK(stage_pick_locked(kCell));
    CHECK(g_mine.cards[kCell] == kCellHerbivore);

    // 5b: same-campaign Cell -> kLoad -> Creature on PlanetA.spo also preserves lock before K_RECORD arrives.
    reset_all();
    apply_guest_record(rec_empty);
    send_cell_card_if_changed(kCellHerbivore);
    fire_world_change(kCell, -1, modes::kLoad, "PlanetA.spo");
    fire_world_change(-1, kCreature, modes::kCreature, "PlanetA.spo");
    CHECK(stage_pick_locked(kCell));

    // 5c: same-campaign Cell -> kEditor -> Creature exit flushes final unsent diet card, while A -> Menu / B does NOT leak it.
    reset_all();
    g_live_cell_card = kCellOmnivore;
    g_sess.fail_send = true;
    guest_cell_tick(modes::kCell, 1.0); // observes Omnivore, send fails -> g_last_cell_card = Omnivore, g_cell_sent = 0
    CHECK(g_sess.cell_cards_sent.empty());
    g_sess.fail_send = false;
    game::g_mode = modes::kEditor;
    guest_cell_tick(modes::kEditor, 1.1); // normal Cell->Editor exit flushes final Omnivore card
    CHECK(g_sess.cell_cards_sent.size() == 1 && g_sess.cell_cards_sent.back() == kCellOmnivore);

    // Now test A -> Menu / B does NOT leak A's unsent Cell card into B.
    reset_all();
    g_live_cell_card = kCellOmnivore;
    g_sess.fail_send = true;
    guest_cell_tick(modes::kCell, 2.0);
    CHECK(g_last_cell_card == kCellOmnivore && g_sess.cell_cards_sent.empty());
    g_sess.fail_send = false;
    fire_world_change(kCell, -1, modes::kMenu, "SaveGame");
    guest_cell_tick(modes::kMenu, 2.1);
    CHECK(g_sess.cell_cards_sent.empty());

    // 6. Control: session reset restores fresh reporting and picking cleanly.
    reset_all();
    send_cell_card_if_changed(kCellCarnivore);
    CHECK(g_sess.cell_cards_sent.size() == 1);
    lifecycle::reset(lifecycle::kSession, true);
    apply_guest_record(rec_empty);
    game::g_mode = modes::kCreature;
    CHECK(!stage_pick_locked(kCell));
    game::g_mode = modes::kCell;
    send_cell_card_if_changed(kCellCarnivore);
    CHECK(g_sess.cell_cards_sent.size() == 2);
}

int main()
{
    test_tribe_card_for();
    test_civ_card_for();
    test_specialty_mappings();
    test_record_tallies_and_update();
    test_codec_and_store_compat();
    test_starting_path_picker();
    test_locked_philosophy();
    test_pending_philosophy();
    test_saved_philosophy();
    test_midgame_philosophy_presets();
    test_midgame_pick_rules_and_update();
    test_midgame_persistence_and_wire();
    test_book_world_isolation();
    test_space_passives_and_disposition_bias();
    test_bug2181_guest_cell_card_campaign_scope();
    if (g_fails) {
        fprintf(stderr, "history_rivals_tests: %d FAILED\n", g_fails);
        return 1;
    }
    printf("history_rivals_tests: ALL PASSED\n");
    return 0;
}
