// Civilization: every player's own money (civ.own_money, BUG-1468; idea and rules from PR #205 by IltonBJSilva). See
// civ_wallet.h and civ_wallet_logic.h; docs/re/civ.md#civ-own-money.
#ifndef CIV_WALLET_STORE_ONLY
#ifndef CIV_WALLET_RUNTIME_ONLY
#include "civ_internal.h"
#include "civ_rivals.h"
#include "civ_wallet.h"
#include "civ_wallet_logic.h"
#include "i18n.h"
#include "net/compat.h"
#include "own_world.h"
#include "wire/civ.h"

#include <cstring>
#include <map>
#include <set>

namespace civ_wallet {

using civ::C;
using civ::H;
using civ::M;
#endif // CIV_WALLET_RUNTIME_ONLY

enum Kind : uint8_t { K_ASK = 1, K_SET = 2, K_ADD = 3, K_REPORT = 4, K_TRANSFER = 5 };
constexpr uintptr_t kWealth = 0x98; // cCivilization mWealth (float; GetMoney returns it for the player civilization)
constexpr double kReportEvery = 2.0, kAskEvery = 5.0;

static bool g_transfer_feedback_fix = true;
#ifndef CIV_WALLET_RUNTIME_ONLY
COOP_FIX("civ.wallet_feedback", "BUG-1971", g_transfer_feedback_fix,
         "civ: acknowledge a guest transfer only after settlement and report refusals to its sender");
#endif

// civ.wallet_row (BUG-1468): a guest with its own wallet does not take the host's shared Civ money total (shared.cpp
// MSG_RES) nor send its spending there. Off: the shared total overwrites the wallet (one money on the guest's screen).
static bool g_row_fix = true;
#ifndef CIV_WALLET_RUNTIME_ONLY
COOP_FIX("civ.wallet_row", "BUG-1468", g_row_fix,
         "civ: with own money a guest's Civ money is its own wallet, not the host's shared total");
#endif
#endif // CIV_WALLET_STORE_ONLY

// ---- the host ----
struct PendingRefund {
    double amount = 0.0;
    double expires_at = 0.0;
    std::string why;
};
struct Guest {
    bool have = false; // the wallet was given (K_SET) in this Civ world
    civwallet::Ledger led;
    std::string key, name; // its stable store key (store.h) and name when the wallet was given
    double verified_spend_pool = 0.0; // host-verified local spend minus built cost (+ sell refunds)
    std::vector<PendingRefund> pending_refunds;
};
// BUG-2146: pending newcomer funding debit awaiting donor's confirmed post-clamping contribution.
struct PendingDonorDebit {
    uint8_t donor = 0;
    uint32_t seq = 0;
    double requested = 0.0;
    uint8_t recipient = 0;
    std::string recipient_key;
};
static std::map<uint8_t, Guest> g_guests;            // by session id
static std::vector<PendingDonorDebit> g_pending_donor_debits;
static std::map<std::string, double> g_kept;         // by store key: a wallet of a player who left, or from disk
static std::map<std::string, std::string> g_kept_name;
static uint32_t g_seq;                               // the host's operations
static uint32_t g_store_serial;
static std::string g_store_world;                    // BUG-2134: full normalized "<slot>/<planet>" bound to g_kept
static uint32_t g_bound_epoch;                       // Civ stage_epoch bound to g_store_world
static uint32_t g_provisional_epoch;                 // Civ stage_epoch of unbound provisional wallets before first bind
#ifndef CIV_WALLET_STORE_ONLY
static bool g_paying_as;                             // PayAs runs
#ifndef CIV_WALLET_RUNTIME_ONLY
CALL_GUARD("civ_wallet.paying_as", g_paying_as);     // BUG-1047: clear on Win32 SEH unwind
#endif
static std::vector<size_t> g_pay_swap_marks;         // game::swap_open marks for active PayAs scopes
#endif
static uint32_t g_host_epoch;                        // game::stage_epoch(kCiv) of the host's wallets
static bool g_merge_due;                             // the store has wallets and the setting is off: back to the host
static bool g_end_due;                               // Space: the store's wallets end
#ifndef CIV_WALLET_STORE_ONLY
// ---- the guest ----
struct GuestPendingOpMeta {
    uint32_t seq = 0;
    double delta = 0.0;
};
// Optional trailing debit receipts appended to K_REPORT after (u32 seq, f64 money) (BUG-2146).
// Legacy 0.8.15 hosts decode wire::civ::WalletOp::read_body and stop after f64 money, ignoring trailing bytes.
constexpr uint32_t kDebitReceiptMagic = 0x52445743u; // "CWDR"
constexpr size_t kMaxDebitReceipts = 16;
struct DebitReceipt {
    uint32_t seq = 0;
    double paid = 0.0;
};
static civwallet::GuestWallet g_guest; // BUG-2120: serialized guest wallet apply state machine
static std::vector<GuestPendingOpMeta> g_guest_pending_meta;
static std::vector<DebitReceipt> g_guest_debit_receipts;
static double g_last_report = -1e9, g_last_ask = -1e9;
// ---- counters (coop.wallet) ----
static struct {
    uint32_t asks, asks_early, asks_refused, sets, adds, reports, reports_bad, charges, refunds, newcomers, kept_back,
        merged, ended, dropped_elsewhere, trades, refused, transfers, requested;
    double income, shared_out, charged, merged_money, traded;
} g_n;

#ifndef CIV_WALLET_RUNTIME_ONLY
static bool setting() { return settings::on(settings::kCivOwnMoney); }
static bool host() { return C.sess && C.sess->role() == net::Role::Host; }
static bool guest() { return C.sess && C.sess->role() == net::Role::Client && C.sess->connected(); }

bool active() { return C.sess && C.sess->role() != net::Role::None && setting() && !civ_rivals::active(); }

// host: guest `id`'s mod reads MSG_CIV_WALLET (civ family minor civwallet::kMinor or newer, the same rev)
static bool peer_reads(uint8_t id)
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    if (!C.sess || !C.sess->peer_families(id, has, fam))
        return false;
    const net::FamilyInfo* mine = net::family_info((uint8_t)net::Family::civ);
    return mine && net::compat::has_minor(fam, has, (uint8_t)net::Family::civ, mine->rev, civwallet::kMinor);
}
// guest: the host's mod sends wallets (its WELCOME's families)
static bool host_reads()
{
    bool has = false;
    std::vector<net::FamilyRev> fam;
    if (!C.sess || !C.sess->host_families(has, fam))
        return false;
    const net::FamilyInfo* mine = net::family_info((uint8_t)net::Family::civ);
    return mine && net::compat::has_minor(fam, has, (uint8_t)net::Family::civ, mine->rev, civwallet::kMinor);
}

// this game's own announced civ minor (HELLO / WELCOME): `coop.manifest plant civ 1 1` makes it play as a 0.7.16.1 peer
// (the lab's old-peer case without an old build); a real older mod has none of this code
static bool self_reads()
{
    if (!C.sess)
        return false;
    const net::FamilyInfo* mine = net::family_info((uint8_t)net::Family::civ);
    return mine && net::compat::has_minor(C.sess->families, true, (uint8_t)net::Family::civ, mine->rev, civwallet::kMinor);
}

// guest: the wallet runs (asks, applies the host's K_SET / K_ADD, reports)
static bool guest_runs()
{
    return guest() && !civ_rivals::active() && civwallet::guest_runs(setting(), host_reads() && self_reads());
}

bool guest_own_money() { return guest() && !civwallet::guest_takes_shared(g_row_fix, guest_runs()); }

static bool in_civ_world() { return game::mode_id() == modes::kCiv && civ::player_civ(); }
static double money_of(void* civ) { return civ ? (double)skg::thiscall<float>(civ::a_GetMoney, civ) : 0; }
static void set_money(void* civ, double v)
{
    if (civ && skg::readable(civ, kWealth + sizeof(float)))
        *(float*)((uint8_t*)civ + kWealth) = (float)civwallet::clamp_money(v);
}
#endif // CIV_WALLET_RUNTIME_ONLY

static void write_debit_receipts(net::Writer& w, const std::vector<DebitReceipt>& receipts)
{
    if (receipts.empty())
        return;
    const size_t n = std::min(receipts.size(), kMaxDebitReceipts);
    w.u32(kDebitReceiptMagic);
    w.u8((uint8_t)n);
    for (size_t i = 0; i < n; i++) {
        w.u32(receipts[i].seq);
        w.f64(receipts[i].paid);
    }
}

static void read_debit_receipts(net::Reader& r, std::vector<DebitReceipt>& out)
{
    out.clear();
    if (r.left() < 5)
        return;
    net::Reader peek = r;
    const uint32_t magic = peek.u32();
    const uint8_t n = peek.u8();
    if (!peek.ok() || magic != kDebitReceiptMagic || n > kMaxDebitReceipts)
        return;
    std::vector<DebitReceipt> parsed;
    parsed.reserve(n);
    for (uint8_t i = 0; i < n; i++) {
        const uint32_t seq = peek.u32();
        const double paid = peek.f64();
        if (!peek.ok() || seq == 0 || !civwallet::amount_ok(paid) || paid < 0.0)
            return;
        parsed.push_back({seq, paid});
    }
    r = peek;
    out = std::move(parsed);
}

static void record_guest_debit_receipt(uint32_t seq, double paid)
{
    if (seq == 0 || !civwallet::amount_ok(paid) || paid < 0.0)
        return;
    for (auto& e : g_guest_debit_receipts) {
        if (e.seq == seq) {
            e.paid = paid;
            return;
        }
    }
    if (g_guest_debit_receipts.size() >= kMaxDebitReceipts)
        g_guest_debit_receipts.erase(g_guest_debit_receipts.begin());
    g_guest_debit_receipts.push_back({seq, paid});
}

static void guest_sync_meta_world(uint32_t epoch, bool elsewhere)
{
    if (epoch != g_guest.world_epoch || elsewhere) {
        g_guest_pending_meta.clear();
        g_guest_debit_receipts.clear();
    }
}

static bool record_applied_ops_debits(bool had_pending_set, double pending_set_val, double cur_balance,
                                      const std::vector<GuestPendingOpMeta>& ops,
                                      const GuestPendingOpMeta* extra_op)
{
    double bal = had_pending_set ? pending_set_val : civwallet::stored_money(cur_balance);
    bool any_debit = false;
    auto step = [&](const GuestPendingOpMeta& m) {
        const double next = civwallet::stored_money(bal + m.delta);
        if (m.delta < 0.0) {
            const double paid = std::max(0.0, bal - next);
            record_guest_debit_receipt(m.seq, paid);
            any_debit = true;
        }
        bal = next;
    };
    for (const auto& m : ops)
        step(m);
    if (extra_op)
        step(*extra_op);
    return any_debit;
}

static void send(uint8_t to, uint8_t kind, uint32_t seq, double v)
{
    net::Writer w;
    wire::civ::WalletOp{kind, seq, v}.write(w);
    C.sess->send_reliable_to(to, net::MSG_CIV_WALLET, w);
}

#endif // CIV_WALLET_STORE_ONLY
static void keep(const Guest& g)
{
    if (g.have && !g.key.empty()) {
        g_kept[g.key] = g.led.value();
        g_kept_name[g.key] = g.name;
        if (!store::world() && g_store_serial == 0 && g_store_world.empty()) {
            const uint32_t cur_epoch = game::stage_epoch(modes::kCiv);
            if (cur_epoch != 0)
                g_provisional_epoch = cur_epoch;
        }
    }
}
static void cancel_pending_donor_debits(uint8_t donor, Guest* g)
{
    for (auto it = g_pending_donor_debits.begin(); it != g_pending_donor_debits.end();) {
        if (it->donor != donor) {
            ++it;
            continue;
        }
        if (g) {
            const uint32_t dseq = it->seq;
            g->led.sent.erase(
                std::remove_if(g->led.sent.begin(), g->led.sent.end(),
                               [dseq](const std::pair<uint32_t, double>& e) { return e.first == dseq; }),
                g->led.sent.end());
        }
        it = g_pending_donor_debits.erase(it);
    }
}
#ifndef CIV_WALLET_RUNTIME_ONLY
static void clear_live_guests()
{
    g_pending_donor_debits.clear();
    for (auto& [p, g] : g_guests) {
        g.have = false;
        g.verified_spend_pool = 0.0;
        g.pending_refunds.clear();
    }
}
#endif
#ifndef CIV_WALLET_STORE_ONLY

// host: an operation on guest `p`'s wallet (+ credit, - charge); returns assigned seq (0 if skipped)
static uint32_t host_op_seq(uint8_t p, double amount)
{
    auto it = g_guests.find(p);
    if (it == g_guests.end() || !it->second.have || !civwallet::amount_ok(amount) || amount == 0)
        return 0;
    uint32_t seq = ++g_seq;
    it->second.led.op(seq, amount);
    send(p, K_ADD, seq, amount);
    g_n.adds++;
    keep(it->second);
    return seq;
}

static void host_op(uint8_t p, double amount) { (void)host_op_seq(p, amount); }

#ifndef CIV_WALLET_RUNTIME_ONLY
static std::set<uint8_t> wallets()
{
    std::set<uint8_t> s;
    for (auto& [p, g] : g_guests)
        if (g.have)
            s.insert(p);
    return s;
}
#endif

bool host_has_wallet(uint8_t player)
{
    auto it = g_guests.find(player);
    return active() && host() && it != g_guests.end() && it->second.have;
}

#ifndef CIV_WALLET_RUNTIME_ONLY
bool sends_request() { return g_transfer_feedback_fix && guest(); }

bool can_transfer_ui()
{
    if (!active() || !in_civ_world())
        return false;
    if (host())
        return !g_guests.empty();
    return guest_runs() && g_guest.have;
}

static bool host_apply_transfer(uint8_t from, uint8_t to, double amount, std::string* err)
{
    void* civ = game::mode_id() == modes::kCiv ? civ::player_civ() : nullptr;
    if (!active() || !host() || !civ) {
        if (err)
            *err = i18n::tr("Own-money transfer is only available in Civilization stage");
        return false;
    }
    if (from == to || !net::is_player(*C.sess, to) || !(amount >= 1.0) || !civwallet::amount_ok(amount)) {
        if (err)
            *err = i18n::tr("Invalid transfer target or amount");
        return false;
    }
    const uint8_t my = C.sess->my_id();
    if (from != my && !host_has_wallet(from)) {
        if (err)
            *err = i18n::tr("Wallet not ready yet");
        return false;
    }
    if (to != my && (!host_has_wallet(to) || own_world::peer_elsewhere(to))) {
        if (err)
            *err = i18n::tr("Partner has no wallet yet");
        return false;
    }
    double bal = from == my ? money_of(civ) : g_guests[from].led.value();
    if (bal < amount) {
        if (err)
            *err = i18n::tr("Not enough Sporebucks");
        return false;
    }
    double recipient = to == my ? money_of(civ) : g_guests[to].led.value();
    if (!civwallet::transfer_fits(bal, recipient, amount)) {
        if (err)
            *err = i18n::tr("Wallet balance limit or rounding would change the transfer amount");
        return false;
    }
    if (from == my)
        set_money(civ, money_of(civ) - amount);
    else
        host_op(from, -amount);
    if (to == my)
        set_money(civ, money_of(civ) + amount);
    else
        host_op(to, amount);
    g_n.transfers++;
    H->log(M, SK_INFO, "civ wallet: player %u transferred $%.0f to player %u", (unsigned)from, amount, (unsigned)to);
    if (C.notice) {
        char b[160];
        snprintf(b, sizeof b, i18n::tr("%s sent $%.0f to %s"),
                 C.sess->name_of(from).c_str(), amount, C.sess->name_of(to).c_str());
        C.notice(b);
    }
    return true;
}

bool transfer(uint8_t to, double amount, std::string* err)
{
    if (!active() || !in_civ_world()) {
        if (err)
            *err = i18n::tr("Own-money transfer is only available in Civilization stage");
        return false;
    }
    if (host())
        return host_apply_transfer(C.sess->my_id(), to, amount, err);
    if (!guest_runs() || !g_guest.have) {
        if (err)
            *err = i18n::tr("Wallet not ready yet");
        return false;
    }
    if (to == C.sess->my_id() || !net::is_player(*C.sess, to) || !(amount >= 1.0) || !civwallet::amount_ok(amount)) {
        if (err)
            *err = i18n::tr("Invalid transfer target or amount");
        return false;
    }
    void* civ = civ::player_civ();
    if (!civ || money_of(civ) < amount) {
        if (err)
            *err = i18n::tr("Not enough Sporebucks");
        return false;
    }
    net::Writer w;
    wire::civ::WalletTransfer{to, amount}.write(w);
    C.sess->send_reliable_to(0, net::MSG_CIV_WALLET, w);
    if (sends_request())
        g_n.requested++;
    else
        g_n.transfers++;
    return true;
}

bool host_paying_as() { return g_paying_as; }

double host_income(void* civ, double gain)
{
    if (!active() || !host() || g_paying_as || !civ || civ != civ::player_civ() || !(gain > 0) || g_guests.empty())
        return 0;
    g_n.income += gain;
    uint32_t pc_pol = civ::pol_of(civ);
    std::vector<std::pair<void*, uint8_t>> pcities;
    for (auto& [city, owner] : civ::g_city_owner)
        if (city && game::listed(city) && skg::readable(city, 0x34) && civ::pol_of(city) == pc_pol)
            pcities.push_back({city, owner});
    // GD-39: weight each player city by economic yield (1 + alive factories + nearest claimed spice derricks).
    std::vector<civwallet::CityYield> yields;
    yields.reserve(pcities.size());
    for (const auto& [city, owner] : pcities) {
        int factories = 0;
        for (void* bl : civ::vec_of((uint8_t*)city + civ::kCityBuildings)) {
            if (bl && game::noun_id(bl) == 0x018EA2CCu &&
                (!skg::readable(bl, civ::kBuildingState + 4) || civ::F<int>(bl, civ::kBuildingState) != 2))
                factories++;
        }
        yields.push_back({owner, factories, 0});
    }
    if (!pcities.empty()) {
        for (const net::Vec3& sp : civ::player_spice_positions(pc_pol)) {
            size_t best = 0;
            float bd = 1e30f;
            for (size_t i = 0; i < pcities.size(); i++) {
                float d = net::dist(civ::city_pos(pcities[i].first), sp);
                if (d < bd) {
                    bd = d;
                    best = i;
                }
            }
            yields[best].spice++;
        }
    }
    auto parts = civwallet::split_income_weighted(gain, yields, C.sess->my_id(), wallets());
    double out = 0;
    for (auto& [p, v] : parts) {
        host_op(p, v);
        out += v;
    }
    if (out > 0) {
        set_money(civ, money_of(civ) - out);
        g_n.shared_out += out;
    }
    return out;
}

double host_windfall(void* civ, double gain)
{
    if (!active() || !host() || g_paying_as || !civ || civ != civ::player_civ() || !(gain > 0) || g_guests.empty())
        return 0;
    auto parts = civwallet::split_windfall(gain, C.sess->my_id(), wallets());
    double out = 0;
    for (auto& [p, v] : parts) {
        host_op(p, v);
        out += v;
    }
    if (out > 0) {
        set_money(civ, money_of(civ) - out);
        g_n.shared_out += out;
    }
    return out;
}

double host_trade_pair(uint8_t a, uint8_t b, double gain)
{
    if (!active() || !host())
        return 0;
    double out = 0;
    for (auto& [p, v] : civwallet::split_pair(gain, a, b, C.sess->my_id(), wallets())) {
        host_op(p, v);
        out += v;
    }
    if (out > 0) {
        g_n.trades++;
        g_n.traded += out;
    }
    return out;
}

bool host_refund(uint8_t player, double amount)
{
    if (!host_has_wallet(player) || player == C.sess->my_id())
        return false;
    host_op(player, amount);
    g_n.refunds++;
    return true;
}
#endif // CIV_WALLET_RUNTIME_ONLY

void host_note_local_credit(uint8_t player, double amount)
{
    if (!active() || !host() || player == C.sess->my_id())
        return;
    auto it = g_guests.find(player);
    if (it != g_guests.end() && it->second.have)
        it->second.led.note_local_credit(amount);
}

static void settle_pending_refunds(uint8_t player, Guest& g, double now)
{
    for (auto it = g.pending_refunds.begin(); it != g.pending_refunds.end();) {
        if (now > it->expires_at || !(it->amount > 0.5)) {
            it = g.pending_refunds.erase(it);
            continue;
        }
        if (!(g.verified_spend_pool > 0.5))
            break;
        double pay = std::min(it->amount, g.verified_spend_pool);
        g.verified_spend_pool -= pay;
        it->amount -= pay;
        host_op(player, pay);
        g_n.refunds++;
        if (C.sess) {
            char t[256];
            snprintf(t, sizeof t, i18n::tr("the host's game could not build your building (%s)%s"),
                     !it->why.empty() ? i18n::tr(it->why.c_str()) : i18n::tr("refused"),
                     i18n::tr(": its price is back in your money"));
            net::Writer nw;
            nw.str8(t);
            C.sess->send_reliable_to(player, net::MSG_NOTICE, nw);
        }
        H->log(M, SK_INFO, "civ wallet: settled verified build refund %.0f for player %u (%s)", pay, (unsigned)player,
               it->why.c_str());
        if (!(it->amount > 0.5))
            it = g.pending_refunds.erase(it);
        else
            ++it;
    }
}

void host_note_planner_settle(uint8_t player, double verified_built_cost, double verified_sell_refund)
{
    if (!active() || !host() || player == C.sess->my_id())
        return;
    auto it = g_guests.find(player);
    if (it == g_guests.end() || !it->second.have)
        return;
    double delta = 0.0;
    if (civwallet::amount_ok(verified_sell_refund) && verified_sell_refund > 0.0)
        delta += verified_sell_refund;
    if (civwallet::amount_ok(verified_built_cost) && verified_built_cost > 0.0)
        delta -= verified_built_cost;
    if (delta != 0.0) {
        it->second.verified_spend_pool =
            std::clamp(it->second.verified_spend_pool + delta, -100000.0, 100000.0);
        settle_pending_refunds(player, it->second, H ? H->time_seconds() : 0.0);
    }
}

double host_request_verified_refund(uint8_t player, double want, const char* why)
{
    if (!host_has_wallet(player) || player == C.sess->my_id() || !civwallet::amount_ok(want) || !(want > 0.5))
        return 0.0;
    auto it = g_guests.find(player);
    if (it == g_guests.end() || !it->second.have)
        return 0.0;
    double now = H ? H->time_seconds() : 0.0;
    Guest& g = it->second;
    settle_pending_refunds(player, g, now);
    double paid_now = 0.0;
    if (g.verified_spend_pool > 0.5) {
        paid_now = std::min(want, g.verified_spend_pool);
        g.verified_spend_pool -= paid_now;
        host_op(player, paid_now);
        g_n.refunds++;
        want -= paid_now;
    }
    if (want > 0.5) {
        if (g.pending_refunds.size() >= 16)
            g.pending_refunds.erase(g.pending_refunds.begin());
        g.pending_refunds.push_back({want, now + 5.0, why ? why : ""});
    }
    return paid_now;
}

#ifndef CIV_WALLET_RUNTIME_ONLY
PayAs::PayAs(int player)
{
    if (!active() || !host() || player < 0 || player == C.sess->my_id())
        return;
    auto it = g_guests.find((uint8_t)player);
    if (it == g_guests.end() || !it->second.have)
        return; // a guest without a wallet (an older peer, not in Civ yet): the shared money pays, as before
    civ_ = civ::player_civ();
    if (!civ_ || !skg::readable(civ_, kWealth + sizeof(float)))
        return;
    if (!g_paying_as)
        g_pay_swap_marks.clear(); // discard any stale mark left by a Win32 SEH unwind
    on_ = true;
    player_ = (uint8_t)player;
    float host_f = civ::F<float>(civ_, kWealth);
    host_money_ = (double)host_f;
    uint32_t host_bits = 0;
    static_assert(sizeof(host_bits) == sizeof(host_f), "float must be 32-bit");
    memcpy(&host_bits, &host_f, sizeof(host_bits));
    size_t mark =
        game::swap_open(game::swap_undo_u32, (uint8_t*)civ_ + kWealth, (uintptr_t)host_bits, "civ_wallet.pay_as");
    g_pay_swap_marks.push_back(mark);
    wallet_ = civwallet::stored_money(it->second.led.value());
    set_money(civ_, wallet_);
    g_paying_as = true;
}

PayAs::~PayAs()
{
    if (!on_)
        return;
    double spent = wallet_ - (double)civ::F<float>(civ_, kWealth);
    H->log(M, SK_INFO, "civ wallet: player %u's purchase in the host's game: wallet %.0f, spent %.0f (the host's money %.0f kept)",
           player_, wallet_, spent, host_money_);
    set_money(civ_, host_money_);
    if (!g_pay_swap_marks.empty()) {
        size_t mark = g_pay_swap_marks.back();
        g_pay_swap_marks.pop_back();
        game::swap_close(mark);
    }
    g_paying_as = !g_pay_swap_marks.empty();
    if (spent != 0 && civwallet::amount_ok(spent)) {
        host_op(player_, -spent);
        if (spent > 0) {
            g_n.charges++;
            g_n.charged += spent;
        }
    }
}
#endif // CIV_WALLET_RUNTIME_ONLY

#endif // CIV_WALLET_STORE_ONLY
#ifndef CIV_WALLET_RUNTIME_ONLY
// ---- the store (record civ.wallet v1: i32 money; docs/01-architecture.md#arch-player-store) ----
// host: bind wallet state to the full resolved slot and store generation; distinguish first binding and
// same-slot live reopening from a slot switch or reload so balances never cross slots (BUG-1724, BUG-2134).
static void host_store_tick()
{
    pstore::Store* w = store::world();
    const uint32_t ser = store::serial();
    if (!w || !ser)
        return;
    const std::string cur_world = store::world_name();
    if (cur_world.empty())
        return;
    if (ser == g_store_serial && cur_world == g_store_world)
        return;
    const uint32_t cur_epoch = game::stage_epoch(modes::kCiv);
    const bool first_bind = (g_store_serial == 0 && g_store_world.empty());
    const bool same_slot = (!g_store_world.empty() && cur_world == g_store_world);
    const bool same_epoch = (cur_epoch != 0 && cur_epoch == g_bound_epoch);
    const bool keep_first_provisional = first_bind && cur_epoch != 0 && g_provisional_epoch == cur_epoch;
    const bool keep_same_slot_live = same_slot && same_epoch;

    std::map<std::string, double> preserved;
    std::map<std::string, std::string> preserved_name;
    if (keep_first_provisional || keep_same_slot_live) {
        for (const auto& [p, g] : g_guests)
            if (g.have && !g.key.empty()) {
                preserved[g.key] = g.led.value();
                preserved_name[g.key] = g.name;
            }
        for (const auto& [k, v] : g_kept)
            if (!preserved.count(k)) {
                preserved[k] = v;
                preserved_name[k] = g_kept_name[k];
            }
    } else {
        clear_live_guests();
    }

    g_store_serial = ser;
    g_store_world = cur_world;
    g_bound_epoch = cur_epoch;
    g_host_epoch = cur_epoch;
    g_provisional_epoch = 0;
    g_kept.clear();
    g_kept_name.clear();
    for (auto& k : w->keys_with(pstore::kRecCivWallet))
        if (const pstore::Record* r = w->get(k, pstore::kRecCivWallet); r && civwallet::stored_ok(r->ver, r->data.size())) {
            pstore::In in(r->data);
            double v = in.i32();
            if (civwallet::amount_ok(v)) {
                g_kept[k] = civwallet::clamp_money(v);
                g_kept_name[k] = w->name_of(k);
            }
        }
    if (keep_first_provisional || keep_same_slot_live) {
        for (const auto& [k, v] : preserved) {
            g_kept[k] = v;
            if (!preserved_name[k].empty() || g_kept_name[k].empty())
                g_kept_name[k] = preserved_name[k];
        }
    }
    g_merge_due = g_end_due = false;
}

#ifndef CIV_WALLET_STORE_ONLY
// host / alone: the kept wallets of a world played with the setting off go back to the host's money once (sum before =
// sum after), and in Space they end (the Civ money is over: docs/re/civ.md#civ-own-money); the records are erased
static void host_store_settle()
{
    pstore::Store* w = store::world();
    if (!w || g_kept.empty() || (C.sess && C.sess->role() == net::Role::Client))
        return;
    // BUG-2153: never merge and erase saved guest wallets while the world's settings file is temporarily unreadable.
    if (settings::unreadable())
        return;
    uint32_t mode = game::mode_id();
    bool off = !setting();
    if (mode == modes::kSpace) {
        g_end_due = true;
    } else if (off && mode == modes::kCiv && civ::player_civ())
        g_merge_due = true;
    if (!g_merge_due && !g_end_due)
        return;
    double sum = 0;
    std::vector<double> kept;
    for (auto& [k, v] : g_kept) {
        kept.push_back(v);
        sum += v;
        w->erase(k, pstore::kRecCivWallet);
    }
    if (g_merge_due) {
        void* civ = civ::player_civ();
        double before = money_of(civ);
        set_money(civ, civwallet::merge_back(before, kept));
        g_n.merged++;
        g_n.merged_money += sum;
        H->log(M, SK_INFO, "civ wallet: the setting is off: %u kept wallets (%.0f) back into the host's money %.0f -> %.0f",
               (unsigned)kept.size(), sum, before, money_of(civ));
        if (C.feed && sum > 0) {
            char b[160];
            snprintf(b, sizeof b, "Own money is off in this session: the players' kept money (%.0f) is back in the shared money", sum);
            C.feed(b);
        }
    } else {
        g_n.ended++;
        H->log(M, SK_INFO, "civ wallet: Space: %u kept Civ wallets (%.0f) end", (unsigned)kept.size(), sum);
    }
    g_kept.clear();
    g_kept_name.clear();
    g_guests.clear();
    g_pending_donor_debits.clear();
    g_merge_due = g_end_due = false;
}
#endif // CIV_WALLET_STORE_ONLY

static void disk_save(pstore::Store& s, int64_t now)
{
    if (!setting())
        return; // nothing is kept with the setting off (the records went back to the host)
    // BUG-2134: hold collection unless wallet state is bound to this exact open store and slot.
    if (&s != store::world() || !g_store_serial || g_store_serial != store::serial() ||
        g_store_world.empty() || g_store_world != s.world)
        return;
    for (auto& [p, g] : g_guests) // the present guests' newest value
        keep(g);
    for (auto& [k, v] : g_kept)
        if (pstore::key_ok(k)) {
            bool live_present = false;
            for (const auto& [p, g] : g_guests) {
                (void)p;
                if (g.key == k) {
                    live_present = true;
                    break;
                }
            }
            // BUG-2170: do not resurrect an offline player evicted at the 64-player cap with a fresh seen timestamp.
            if (!live_present && s.was_pruned(k))
                continue;
            pstore::Out o;
            o.i32((int32_t)std::lround(civwallet::clamp_money(v)));
            s.put(k, g_kept_name[k], pstore::kRecCivWallet, civwallet::kRecVer, o.d, now,
                  /*drop_empty=*/false, /*touch_seen=*/live_present);
        }
}
static bool g_store_reg = store::add({pstore::kRecCivWallet, disk_save,
                                      [](const std::string& from, const std::string& to) {
                                          auto res = civwallet::adopt_kept(g_kept, g_kept_name, from, to);
                                          if (!res.moved)
                                              return;
                                          for (auto& [p, g] : g_guests) {
                                              std::string live_key = g.key.empty() ? store::key_of(p) : g.key;
                                              if (live_key != to)
                                                  continue;
                                              g.key = to;
                                              if (C.sess)
                                                  g.name = C.sess->name_of(p);
                                              if (!g.have)
                                                  continue;
                                              uint32_t seq = ++g_seq;
                                              cancel_pending_donor_debits(p, &g);
                                              civwallet::apply_adopt_to_ledger(g.led, seq, res.value);
                                              g.verified_spend_pool = 0.0;
                                              g.pending_refunds.clear();
                                              keep(g);
                                              if (C.sess && host()) {
                                                  send(p, K_SET, seq, res.value);
                                                  g_n.sets++;
                                              }
                                              if (H)
                                                  H->log(M, SK_INFO,
                                                         "civ wallet: adopted stored wallet %.0f applied to active player %u (seq %u)",
                                                         res.value, p, seq);
                                          }
                                      },
                                      host_store_tick}); // BUG-2134: rebind wallets when a save opens a store before tick()
#endif // CIV_WALLET_RUNTIME_ONLY
#ifndef CIV_WALLET_STORE_ONLY

static void host_ask(uint8_t from)
{
    g_n.asks++;
    void* civ = civ::player_civ();
    if (!civ || game::mode_id() != modes::kCiv) {
        g_n.asks_early++; // the guest asks again every few seconds until the host plays its Civ world
        return;
    }
    host_store_tick();
    if (!civwallet::host_gives(setting(), peer_reads(from) && self_reads(), own_world::peer_elsewhere(from))) {
        g_n.asks_refused++;
        return;
    }
    Guest& g = g_guests[from];
    std::string k = store::key_of(from);
    auto it = k.empty() ? g_kept.end() : g_kept.find(k);
    double v;
    const char* how;
    std::vector<PendingDonorDebit> new_debits;
    if (g.have) { // asked again (its answer crossed a new ask): the wallet it has
        v = g.led.value();
        how = "again";
    } else if (it != g_kept.end()) {
        v = it->second;
        g_n.kept_back++;
        how = "kept";
    } else { // GD-39 / BUG-2146: credit host's actual contribution immediately; settle each donor guest once after clamping
        std::map<uint8_t, double> existing;
        for (auto& [p, eg] : g_guests)
            if (p != from && eg.have)
                existing[p] = eg.led.value();
        auto sp = civwallet::proportional_newcomer_shares(money_of(civ), existing);
        if (sp.host_deduct > 0)
            set_money(civ, money_of(civ) - sp.host_deduct);
        for (auto& [p, d] : sp.guest_deducts) {
            if (d > 0.0) {
                uint32_t dseq = host_op_seq(p, -d);
                if (dseq != 0)
                    new_debits.push_back({p, dseq, d, from, k});
            }
        }
        v = sp.host_deduct;
        g_n.newcomers++;
        how = "a new part";
    }
    uint32_t seq = ++g_seq;
    g.have = true;
    g.key = k;
    g.name = C.sess->name_of(from);
    g.led.set(seq, v);
    g.verified_spend_pool = 0.0;
    g.pending_refunds.clear();
    keep(g);
    for (auto& ob : new_debits)
        g_pending_donor_debits.push_back(std::move(ob));
    send(from, K_SET, seq, v);
    g_n.sets++;
    H->log(M, SK_INFO, "civ wallet: player %u gets its own money %.0f (%s)", from, v, how);
}

static void apply_guest_outcome(void* civ, const civwallet::GuestWallet::Outcome& out)
{
    if (out.status != civwallet::GuestWallet::Status::Applied || !civ)
        return;
    set_money(civ, out.balance);
    g_n.sets += out.sets_applied;
    g_n.adds += out.adds_applied;
    if (out.show_feed && C.feed) {
        char b[128];
        snprintf(b, sizeof b, "Your own money: %.0f (the host's setting: every player has its own money)", out.balance);
        C.feed(b);
    }
}

void on_message(uint8_t from, net::Reader& r)
{
    if (!C.sess)
        return;
    uint8_t kind = r.u8();
    if (host()) {
        if (from == C.sess->my_id() || (!active() && (kind != K_TRANSFER || !g_transfer_feedback_fix)))
            return;
        if (kind == K_ASK && r.ok()) {
            host_ask(from);
        } else if (kind == K_REPORT) {
            wire::civ::WalletOp op;
            const bool ok = op.read_body(kind, r);
            std::vector<DebitReceipt> receipts;
            if (ok)
                read_debit_receipts(r, receipts);
            auto it = g_guests.find(from);
            const double expected = (it != g_guests.end() && it->second.have) ? it->second.led.predicted(op.seq) : 0.0;
            const double credit_before =
                (it != g_guests.end() && it->second.have) ? it->second.led.local_credit_budget : 0.0;
            if (!ok || it == g_guests.end() || !it->second.have || !it->second.led.report(op.seq, op.v)) {
                g_n.reports_bad++;
                return;
            }
            g_n.reports++;
            // BUG-2146: settle each pending newcomer donor debit for `from` with seq <= op.seq ONCE,
            // using the donor's actual post-clamping debit receipt; never infer from earlier unrelated reports.
            double clamp_shortfall = 0.0;
            std::vector<std::pair<PendingDonorDebit, double>> settled;
            for (auto pit = g_pending_donor_debits.begin(); pit != g_pending_donor_debits.end();) {
                if (pit->donor != from || pit->seq > op.seq) {
                    ++pit;
                    continue;
                }
                double actual_paid = 0.0;
                bool found_receipt = false;
                for (const auto& rc : receipts) {
                    if (rc.seq == pit->seq) {
                        actual_paid = std::clamp(rc.paid, 0.0, pit->requested);
                        found_receipt = true;
                        break;
                    }
                }
                if (!found_receipt) {
                    // Legacy 0.8.15 donor (no CWDR receipt): strictly positive balance without local sell credit
                    // proves clamping at 0 did not occur; balance at 0 settles conservatively so no money is created.
                    actual_paid = (credit_before <= 0.5 && it->second.led.reported > 0.5) ? pit->requested : 0.0;
                }
                clamp_shortfall += std::max(0.0, pit->requested - actual_paid);
                settled.push_back({*pit, actual_paid});
                pit = g_pending_donor_debits.erase(pit);
            }
            double drop = expected - it->second.led.reported + clamp_shortfall;
            if (std::isfinite(drop) && std::fabs(drop) > 0.5) {
                it->second.verified_spend_pool =
                    std::clamp(it->second.verified_spend_pool + drop, -100000.0, 100000.0);
                settle_pending_refunds(from, it->second, H ? H->time_seconds() : 0.0);
            }
            keep(it->second);
            for (const auto& [ob, paid] : settled) {
                if (!(paid > 0.0))
                    continue;
                auto rit = g_guests.find(ob.recipient);
                if (rit != g_guests.end() && rit->second.have &&
                    (ob.recipient_key.empty() || rit->second.key == ob.recipient_key)) {
                    host_op(ob.recipient, paid);
                } else if (!ob.recipient_key.empty() && g_kept.count(ob.recipient_key)) {
                    g_kept[ob.recipient_key] = civwallet::clamp_money(g_kept[ob.recipient_key] + paid);
                } else {
                    host_op(ob.donor, paid);
                }
            }
        } else if (kind == K_TRANSFER) {
            wire::civ::WalletTransfer tr;
            const bool ok = tr.read_body(r);
            std::string err;
            if (!ok || own_world::peer_elsewhere(from) || !host_apply_transfer(from, tr.to, tr.amount, &err)) {
                g_n.refused++;
                if (ok && g_transfer_feedback_fix) {
                    net::Writer reply;
                    reply.str8(err.empty() ? i18n::tr("Transfer failed") : err);
                    C.sess->send_reliable_to(from, net::MSG_NOTICE, reply);
                }
            }
        }
        return;
    }
    if (from != 0 || (kind != K_SET && kind != K_ADD) || !guest_runs())
        return;
    wire::civ::WalletOp op;
    if (!op.read_body(kind, r))
        return;
    const uint32_t seq = op.seq;
    const double v = op.v;
    const uint32_t epoch = game::stage_epoch(modes::kCiv);
    const bool elsewhere = own_world::elsewhere();
    const bool in_civ_mode = (game::mode_id() == modes::kCiv);
    void* civ = in_civ_mode ? civ::player_civ() : nullptr;
    const bool has_civ = (civ != nullptr);
    guest_sync_meta_world(epoch, elsewhere);
    civwallet::GuestWallet::Outcome out;
    if (kind == K_SET) {
        out = g_guest.on_set(epoch, elsewhere, seq, v, in_civ_mode, has_civ);
        if (out.status != civwallet::GuestWallet::Status::Ignored)
            g_guest_pending_meta.clear();
    } else {
        const bool had_ps = g_guest.has_pending_set;
        const double ps_val = g_guest.pending_set_value;
        const double cur_bal = has_civ ? money_of(civ) : 0.0;
        out = g_guest.on_add(epoch, elsewhere, seq, v, in_civ_mode, has_civ, cur_bal);
        if (out.status == civwallet::GuestWallet::Status::Deferred) {
            g_guest_pending_meta.push_back({seq, v});
        } else if (out.status == civwallet::GuestWallet::Status::Overflow) {
            g_guest_pending_meta.clear();
            g_guest_debit_receipts.clear();
        } else if (out.status == civwallet::GuestWallet::Status::Applied) {
            GuestPendingOpMeta extra{seq, v};
            if (record_applied_ops_debits(had_ps, ps_val, cur_bal, g_guest_pending_meta, &extra))
                g_guest.need_report = true;
            g_guest_pending_meta.clear();
        }
    }
    if (out.status == civwallet::GuestWallet::Status::Overflow && H)
        H->log(M, SK_INFO, "civ wallet: pending queue overflow at seq %u; requesting authoritative resync", seq);
    apply_guest_outcome(civ, out);
}

// a leaver keeps its wallet by its key (it gets it back when it joins again)
static void forget_guest_slot(uint8_t id)
{
    // If this departing slot was an unkeyed recipient of a pending donor debit, detach the slot id so a
    // replacement joining into the same slot cannot inherit the payout (BUG-2146).
    for (auto& ob : g_pending_donor_debits) {
        if (ob.recipient == id && ob.recipient_key.empty())
            ob.recipient = 0xFF;
    }
    auto it = g_guests.find(id);
    if (it == g_guests.end()) {
        cancel_pending_donor_debits(id, nullptr);
        return;
    }
    cancel_pending_donor_debits(id, &it->second);
    keep(it->second);
    g_guests.erase(it);
}
#ifndef CIV_WALLET_RUNTIME_ONLY
PLAYER_STATE("civ.wallet",
             [](uint8_t id) { forget_guest_slot(id); },
             [](uint8_t id) -> size_t { return g_guests.count(id); });
#endif

static void reset_session()
{
    for (auto& [p, g] : g_guests) {
        cancel_pending_donor_debits(p, &g);
        keep(g);
    }
    g_guests.clear();
    g_pending_donor_debits.clear();
    g_guest.reset();
    g_guest_pending_meta.clear();
    g_guest_debit_receipts.clear();
    g_last_report = -1e9;
    g_last_ask = -1e9;
    g_paying_as = false;
    g_pay_swap_marks.clear();
    g_host_epoch = 0;
}
#ifndef CIV_WALLET_RUNTIME_ONLY
LIFECYCLE_HOOK("civ.wallet", lifecycle::kSessionEnd, -43, [](const lifecycle::Ctx&) { reset_session(); }, false);
#endif

void tick(double now)
{
    if (!C.sess || C.sess->role() != net::Role::Client) { // the host, or alone
        // BUG-1724: detect Civ epoch change BEFORE switching store serials so World A balances are flushed to
        // World A only when still on the same store serial, never overwriting World B's g_kept.
        bool store_changed = store::world() && store::serial() != g_store_serial;
        if (host() && active()) {
            uint32_t e = game::stage_epoch(modes::kCiv);
            if (e != g_host_epoch) {
                g_host_epoch = e;
                for (auto& [p, g] : g_guests) {
                    cancel_pending_donor_debits(p, &g);
                    if (civwallet::flush_guests_into_kept(store_changed))
                        keep(g);
                    g.have = false;
                }
                g_pending_donor_debits.clear();
            }
        }
        host_store_tick();
        host_store_settle();
        if (!host() || !active())
            return;
        for (auto& [p, g] : g_guests) {
            if (g.have && own_world::peer_elsewhere(p)) { // it plays a world of its own: its money there is not this one
                cancel_pending_donor_debits(p, &g);
                keep(g);
                g.have = false;
                g.verified_spend_pool = 0.0;
                g.pending_refunds.clear();
                g_n.dropped_elsewhere++;
            } else if (g.have && !g.pending_refunds.empty()) {
                settle_pending_refunds(p, g, now);
            }
        }
        return;
    }
    if (!guest_runs())
        return;
    const uint32_t epoch = game::stage_epoch(modes::kCiv);
    const bool elsewhere = own_world::elsewhere();
    guest_sync_meta_world(epoch, elsewhere);
    g_guest.sync_world(epoch, elsewhere);
    if (elsewhere)
        return;
    if (!in_civ_world()) // an editor keeps the wallet (the stage's world is the same)
        return;
    void* civ = civ::player_civ();
    const bool had_ps = g_guest.has_pending_set;
    const double ps_val = g_guest.pending_set_value;
    const double cur_bal = civ ? money_of(civ) : 0.0;
    auto fl = g_guest.flush(true, civ != nullptr, cur_bal);
    if (fl.status == civwallet::GuestWallet::Status::Applied) {
        if (record_applied_ops_debits(had_ps, ps_val, cur_bal, g_guest_pending_meta, nullptr))
            g_guest.need_report = true;
        g_guest_pending_meta.clear();
    }
    apply_guest_outcome(civ, fl);
    if (!g_guest.have) {
        if (g_guest.need_resync || now - g_last_ask >= kAskEvery) { // until the host plays its Civ world and answers
            g_last_ask = now;
            send(0, K_ASK, 0, 0);
            g_guest.note_ask_sent();
            g_n.asks++;
        }
        return;
    }
    if (g_guest.can_report() && (g_guest.need_report || now - g_last_report >= kReportEvery)) {
        g_last_report = now;
        g_guest.need_report = false;
        net::Writer w;
        wire::civ::WalletOp{K_REPORT, g_guest.applied_seq, money_of(civ)}.write(w);
        std::vector<DebitReceipt> to_send;
        for (auto it = g_guest_debit_receipts.begin(); it != g_guest_debit_receipts.end();) {
            if (it->seq <= g_guest.applied_seq) {
                to_send.push_back(*it);
                it = g_guest_debit_receipts.erase(it);
            } else {
                ++it;
            }
        }
        write_debit_receipts(w, to_send);
        C.sess->send_reliable_to(0, net::MSG_CIV_WALLET, w);
        g_n.reports++;
    }
}

#ifndef CIV_WALLET_RUNTIME_ONLY
std::string status()
{
    char b[520];
    snprintf(b, sizeof b,
             "civ wallet: setting=%s active=%d role=%s own=%d have=%d applied=%u asks=%u early=%u refused_asks=%u sets=%u "
             "adds=%u reports=%u bad=%u charges=%u charged=%.0f refunds=%u newcomers=%u kept_back=%u income=%.0f "
             "shared_out=%.0f trades=%u traded=%.0f transfers=%u requested=%u refused=%u merged=%u/%.0f ended=%u dropped_elsewhere=%u row_fix=%d\n",
             setting() ? "on" : "off", (int)active(), host() ? "host" : guest() ? "guest" : "none", (int)guest_own_money(),
             (int)g_guest.have, g_guest.applied_seq, g_n.asks, g_n.asks_early, g_n.asks_refused, g_n.sets, g_n.adds,
             g_n.reports, g_n.reports_bad, g_n.charges, g_n.charged, g_n.refunds, g_n.newcomers, g_n.kept_back,
             g_n.income, g_n.shared_out, g_n.trades, g_n.traded, g_n.transfers, g_n.requested, g_n.refused, g_n.merged,
             g_n.merged_money, g_n.ended, g_n.dropped_elsewhere, (int)g_row_fix);
    std::string s = b;
    if (void* civ = civ::player_civ(); civ && game::mode_id() == modes::kCiv) {
        snprintf(b, sizeof b, "money=%.0f\n", money_of(civ));
        s += b;
    }
    for (auto& [p, g] : g_guests) {
        snprintf(b, sizeof b, "player %u: wallet=%.0f have=%d unconfirmed=%u\n", p, g.led.value(), (int)g.have,
                 (unsigned)g.led.sent.size());
        s += b;
    }
    for (auto& [k, v] : g_kept) {
        snprintf(b, sizeof b, "kept %s (%s): %.0f\n", k.c_str(), g_kept_name[k].c_str(), v);
        s += b;
    }
    return s;
}

int command(void*, int argc, const char* const* argv, SkOut* out)
{
    std::string sub = argc > 1 ? argv[1] : "";
    if (sub == "income" && argc > 2) { // tests: as if the game's city tick paid the player civilization this income now
        void* civ = civ::player_civ();
        double v = atof(argv[2]);
        if (!civ || !host() || !(v > 0) || !civwallet::amount_ok(v)) {
            H->out_printf(out, "host in Civ only, a positive amount\n");
            return 1;
        }
        double before = money_of(civ);
        set_money(civ, before + v);
        double gain = money_of(civ) - before;
        double parts = host_income(civ, gain);
        shared::note_passive(2, gain - parts);
        H->out_printf(out, "income %.0f paid, %.0f to the guests\n", gain, parts);
        return 0;
    }
    if (sub == "send" && argc > 3) {
        int to = atoi(argv[2]);
        double v = atof(argv[3]);
        std::string err;
        if (to < 0 || to > 254 || !transfer((uint8_t)to, v, &err)) {
            H->out_printf(out, "transfer refused: %s\n", err.empty() ? "invalid args" : err.c_str());
            return 1;
        }
        H->out_printf(out, sends_request() ? "requested $%.0f for player %d\n" : "sent $%.0f to player %d\n", v, to);
        return 0;
    }
    H->out_printf(out, "%s", status().c_str());
    return 0;
}

} // namespace civ_wallet
#endif // CIV_WALLET_RUNTIME_ONLY
#endif // CIV_WALLET_STORE_ONLY
