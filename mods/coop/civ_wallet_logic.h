// The rules of every player's own Civ money (the session setting civ.own_money, BUG-1468; idea and rules from PR #205
// by IltonBJSilva). civ_wallet.cpp is the game glue; docs/re/civ.md#civ-own-money. Portable (no Windows, no game):
// tests/civ_tests.cpp checks them natively.
//
// * The host keeps every guest's wallet; the host's own wallet is its game's money (cCivilization +0x98).
// * Income: the host's game earns it (guests ignore AddMoney for the player civilization, civ.cpp h_AddMoney). The
//   game's passive city income (the 6 s city and spice tick, the trade deliveries: the return addresses of BUG-1236,
//   docs/re/civ.md#civ-income-addmoney) is split by the player cities each player owns (civ.cpp g_city_owner); a shared
//   city (the capital while a player would have none) counts for every player with a wallet in equal parts; a city of
//   a player without a wallet (away, an older peer, not in Civ yet) stays with the host. Every other gain of the host's
//   game (a refund, a gift of another nation, a hut's loot) is the host's.
// * A guest's purchase that the host's game makes (a vehicle, a city bought, a superweapon) is paid from that guest's
//   wallet, which the host knows: the guest's last report plus the host's credits and charges the guest has not
//   confirmed yet (Ledger).
// * A guest the host never saw in this world gets an equal part of the host's money (money moves, none is made); a
//   rejoin gets its kept wallet (the per-player store, record civ.wallet).
// * A session that plays the world with the setting off gives the kept wallets back to the host's money once.
#pragma once

#include <cmath>
#include <cstdint>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace civwallet {

// the civ family's minor of 0.7.17 (net/messages.def): a peer from it knows MSG_CIV_WALLET; an older one (0.7.16.1:
// civ 1.1) plays the shared money as before, the host gives it no wallet and its cities' income stays with the host
constexpr uint16_t kMinor = 2;

constexpr double kMoneyMax = 99999999.0; // the game's money clamps to 0..99 999 999 (shared.cpp money_clamp)

inline bool amount_ok(double v) { return std::isfinite(v) && v >= -kMoneyMax && v <= kMoneyMax; }
inline double clamp_money(double v) { return !std::isfinite(v) || v < 0 ? 0 : v > kMoneyMax ? kMoneyMax : v; }

// BUG-1899 / BUG-1900: The engine writes +0x98 as a float after every change. At the
// wallet ceiling the stored float is 100000000, while the portable balance is capped at 99999999.
inline double stored_money(double v) { return static_cast<float>(clamp_money(v)); }

inline double apply_pending(double balance, const std::vector<double>& pending)
{
    for (double delta : pending)
        balance = stored_money(balance + delta);
    return balance;
}

// BUG-1904: Verify both float writes before moving money. Keep sub-unit rounding
// from fractional income, but a transfer must settle to the requested whole Sporebucks.
inline bool transfer_fits(double from, double to, double amount)
{
    if (!amount_ok(amount) || amount < 1 || !std::isfinite(from) || !std::isfinite(to) ||
        from < amount || to < 0 || to + amount > kMoneyMax)
        return false;
    const double payer = stored_money(from);
    const double recipient = stored_money(to);
    const double debit = payer - stored_money(payer - amount);
    const double credit = stored_money(recipient + amount) - recipient;
    return std::abs(debit - amount) < 0.5 && std::abs(credit - amount) < 0.5 && std::abs(debit - credit) < 0.5;
}

constexpr uint8_t kSharedCity = 0xFD; // civ_internal.h kShared

// the guests' parts of an income `gain` the host's game took: `owners` has one entry per player city (its owner id,
// kSharedCity for a shared one), `host` is the host's id, `wallets` the guests that have a wallet now. What is not in
// the result stays with the host.
inline std::map<uint8_t, double> split_income(double gain, const std::multiset<uint8_t>& owners, uint8_t host,
                                              const std::set<uint8_t>& wallets)
{
    std::map<uint8_t, double> out;
    if (!(gain > 0) || !std::isfinite(gain) || owners.empty())
        return out;
    const double per_city = gain / (double)owners.size();
    size_t guests = 0;
    for (uint8_t g : wallets)
        guests += g != host;
    const double holders = 1.0 + (double)guests; // the host and every guest with a wallet
    for (uint8_t o : owners) {
        if (o == kSharedCity) {
            for (uint8_t g : wallets)
                if (g != host)
                    out[g] += per_city / holders;
        } else if (o != host && wallets.count(o))
            out[o] += per_city;
    }
    return out;
}

// GD-39: weighted income split by each city's economic yield (1 + factories + claimed spice).
// Falls back to equal per-city weight when all cities have 0 factories and 0 spice (single-city tests stay identical).
struct CityYield {
    uint8_t owner = 0;
    int factories = 0;
    int spice = 0;
};

inline double city_income_weight(const CityYield& c)
{
    int f = c.factories > 0 ? c.factories : 0;
    int s = c.spice > 0 ? c.spice : 0;
    return 1.0 + (double)f + (double)s;
}

inline std::map<uint8_t, double> split_income_weighted(double gain, const std::vector<CityYield>& cities, uint8_t host,
                                                       const std::set<uint8_t>& wallets)
{
    std::map<uint8_t, double> out;
    if (!(gain > 0) || !std::isfinite(gain) || cities.empty())
        return out;
    bool any_yield = false;
    double total_w = 0.0;
    for (const auto& c : cities) {
        if (c.factories > 0 || c.spice > 0)
            any_yield = true;
        total_w += city_income_weight(c);
    }
    if (!any_yield || !(total_w > 0.0))
        total_w = (double)cities.size();
    size_t guests = 0;
    for (uint8_t g : wallets)
        guests += g != host;
    const double holders = 1.0 + (double)guests;
    for (const auto& c : cities) {
        double w = any_yield ? city_income_weight(c) : 1.0;
        double share = gain * (w / total_w);
        if (c.owner == kSharedCity) {
            for (uint8_t g : wallets)
                if (g != host)
                    out[g] += share / holders;
        } else if (c.owner != host && wallets.count(c.owner)) {
            out[c.owner] += share;
        }
    }
    return out;
}

// GD-39: non-passive unattributed windfalls (tribe hut loot, NPC gifts) split equally across host and active guest wallets.
inline std::map<uint8_t, double> split_windfall(double gain, uint8_t host, const std::set<uint8_t>& wallets)
{
    std::map<uint8_t, double> out;
    if (!(gain > 0) || !std::isfinite(gain))
        return out;
    size_t guests = 0;
    for (uint8_t g : wallets)
        guests += g != host;
    if (!guests)
        return out;
    const double share = gain / (1.0 + (double)guests);
    for (uint8_t g : wallets)
        if (g != host)
            out[g] = share;
    return out;
}

// the trade between the players' cities (civ_host.cpp trade_tick): a pair's `gain` goes half to each end; an end
// without a wallet (the host, or a guest without one) is the host's part. Returns the guests' parts.
inline std::map<uint8_t, double> split_pair(double gain, uint8_t a, uint8_t b, uint8_t host, const std::set<uint8_t>& wallets)
{
    std::map<uint8_t, double> out;
    if (!(gain > 0) || !std::isfinite(gain))
        return out;
    for (uint8_t o : {a, b})
        if (o != host && wallets.count(o))
            out[o] += gain / 2;
    return out;
}

// a newcomer's first wallet: an equal part of the host's money among the players with a wallet after it arrives
// (`holders` counts the host, the guests with a wallet and the newcomer); whole money, never more than the host has
inline double newcomer_share(double host_money, int holders)
{
    if (!(host_money > 0) || !std::isfinite(host_money) || holders < 2)
        return 0;
    return std::floor(clamp_money(host_money) / (double)holders);
}

// GD-39: fund a mid-stage newcomer proportionally from all existing wallet holders (host + active guests)
// so the host does not bear 100% of the newcomer funding cost alone.
struct NewcomerSplit {
    double host_deduct = 0;
    std::map<uint8_t, double> guest_deducts;
    double newcomer_amount = 0;
};

inline NewcomerSplit proportional_newcomer_shares(double host_money, const std::map<uint8_t, double>& guest_wallets)
{
    NewcomerSplit out;
    int holders = 2 + (int)guest_wallets.size(); // host + existing guests + newcomer
    if (holders < 2)
        return out;
    double h = newcomer_share(host_money, holders);
    out.host_deduct = h;
    out.newcomer_amount = h;
    for (const auto& [pid, bal] : guest_wallets) {
        double g = newcomer_share(bal, holders);
        if (g > 0) {
            out.guest_deducts[pid] = g;
            out.newcomer_amount += g;
        }
    }
    out.newcomer_amount = clamp_money(out.newcomer_amount);
    return out;
}

// the kept wallets go back into the host's money (a session with the setting off on a world that has them): the new
// money of the host; nothing is made or lost but the game's cap
inline double merge_back(double host_money, const std::vector<double>& kept)
{
    double v = clamp_money(host_money);
    for (double k : kept)
        if (amount_ok(k) && k > 0)
            v += k;
    return clamp_money(v);
}

// the host's view of one guest's wallet: the guest reports its money and the last host operation it applied; the
// operations it has not applied yet are added on top
struct Ledger {
    double reported = 0;
    uint32_t acked = 0;                           // the last host operation the guest applied
    uint32_t last_sent = 0;                       // BUG-1724: highest seq ever sent by host to this ledger
    double local_credit_budget = 0;               // BUG-1724: host-verified local planner sell refund credit
    std::deque<std::pair<uint32_t, double>> sent; // host operations (seq, +credit / -charge) not confirmed yet

    void set(uint32_t seq, double v)
    {
        reported = stored_money(v);
        acked = seq;
        last_sent = seq;
        local_credit_budget = 0;
        sent.clear();
    }
    void op(uint32_t seq, double amount)
    {
        if (seq > last_sent)
            last_sent = seq;
        sent.push_back({seq, amount});
    }
    // BUG-1724: record a host-verified local credit (e.g. planner building/turret sell refund in Together mode)
    // so the guest's next K_REPORT may legitimately rise by up to that verified amount.
    void note_local_credit(double amount)
    {
        if (amount_ok(amount) && amount > 0.0)
            local_credit_budget = clamp_money(local_credit_budget + amount);
    }
    double predicted(uint32_t applied) const
    {
        double balance = reported;
        for (const auto& s : sent) {
            if (s.first > applied)
                break;
            balance = stored_money(balance + s.second);
        }
        return balance;
    }
    // a report: false (ignored) when it is older than the last one, exceeds last_sent, is not a sane amount,
    // or attempts to jump above host-known expected balance + verified local credits (BUG-1724).
    bool report(uint32_t applied, double money)
    {
        if (!std::isfinite(money) || money < 0.0 || applied < acked || applied > last_sent)
            return false;
        const double expected = predicted(applied);
        // Compare against the reachable float. A fixed +1 allowance compounds on every report.
        if (money > stored_money(expected + local_credit_budget))
            return false;
        const double actual = stored_money(money);
        if (actual > expected) {
            double used = actual - expected;
            local_credit_budget = used >= local_credit_budget ? 0.0 : (local_credit_budget - used);
        }
        acked = applied;
        reported = actual;
        while (!sent.empty() && sent.front().first <= applied)
            sent.pop_front();
        return true;
    }
    double value() const { return clamp_money(predicted(last_sent)); }
};

// BUG-1724: cross-world store switch helper. Before switching g_store_serial from World A to World B,
// flush World A's active guest wallets ONLY into World A's kept map (when store_serial has not changed yet);
// when switching to a new store_serial, clear guest `have` flags WITHOUT copying World A balances into World B.
inline bool flush_guests_into_kept(bool store_changed) { return !store_changed; }

// Host adoption helper: moves a kept wallet from `from` to `to` and returns the adopted balance so the caller
// can synchronously update any active Guest ledger (advancing seq to reject in-flight stale K_REPORTs) before
// store::collect() runs disk_save().
struct AdoptResult {
    bool moved = false;
    double value = 0.0;
};

inline AdoptResult adopt_kept(std::map<std::string, double>& kept, std::map<std::string, std::string>& kept_name,
                              const std::string& from, const std::string& to)
{
    auto it = kept.find(from);
    if (from == to || it == kept.end())
        return {};
    double val = clamp_money(it->second);
    kept[to] = val;
    if (auto nit = kept_name.find(from); nit != kept_name.end()) {
        if (kept_name[to].empty())
            kept_name[to] = nit->second;
        kept_name.erase(nit);
    }
    kept.erase(it);
    return {true, val};
}

inline void apply_adopt_to_ledger(Ledger& led, uint32_t new_seq, double adopted_value)
{
    led.set(new_seq, clamp_money(adopted_value));
}

// Guest deferred K_SET when an authoritative reset/adopt arrives while the guest is temporarily in an Editor.
struct PendingSet {
    bool active = false;
    uint32_t seq = 0;
    double value = 0.0;
};

// Guest-side serialized wallet state machine (BUG-2120 / TCV-01).
// Separates newest accepted host sequence (accepted_seq) from the newest sequence
// actually committed to the live Civ player (applied_seq). Only commits to a live
// player civilization in modes::kCiv; deferred K_SET and K_ADD operations are folded
// in order via stored_money() and flushed before emitting K_REPORT.
struct GuestWallet {
    static constexpr size_t kMaxPendingOps = 256;

    enum class Status : uint8_t { Ignored, Deferred, Applied, Overflow };

    struct Outcome {
        Status status = Status::Ignored;
        double balance = 0.0;
        uint32_t sets_applied = 0;
        uint32_t adds_applied = 0;
        bool show_feed = false;
    };

    bool have = false;
    bool asked = false;
    uint32_t world_epoch = 0;
    uint32_t accepted_seq = 0;
    uint32_t applied_seq = 0;
    bool has_pending_set = false;
    double pending_set_value = 0.0;
    std::vector<double> pending_ops;
    bool pending_feed = false;
    bool need_report = false;
    bool need_resync = false;

    void reset()
    {
        have = false;
        asked = false;
        world_epoch = 0;
        accepted_seq = 0;
        applied_seq = 0;
        has_pending_set = false;
        pending_set_value = 0.0;
        pending_ops.clear();
        pending_feed = false;
        need_report = false;
        need_resync = true;
    }

    bool sync_world(uint32_t epoch, bool elsewhere)
    {
        bool changed = (epoch != world_epoch);
        if (changed || elsewhere) {
            world_epoch = epoch;
            have = false;
            asked = false;
            accepted_seq = 0;
            applied_seq = 0;
            has_pending_set = false;
            pending_set_value = 0.0;
            pending_ops.clear();
            pending_feed = false;
            need_report = false;
            need_resync = true;
        }
        return changed;
    }

    void note_ask_sent()
    {
        asked = true;
        need_resync = false;
    }

    bool has_pending() const { return has_pending_set || !pending_ops.empty(); }

    bool can_report() const { return have && applied_seq > 0 && !has_pending(); }

    Outcome on_set(uint32_t epoch, bool elsewhere, uint32_t seq, double value, bool in_civ_mode, bool has_civ)
    {
        sync_world(epoch, elsewhere);
        if (elsewhere || epoch == 0 || !asked || seq == 0 || !amount_ok(value) || value < 0.0)
            return {};
        if (seq <= accepted_seq)
            return {};
        const bool first_sync = !have;
        have = true;
        accepted_seq = seq;
        need_resync = false;
        pending_ops.clear();
        if (in_civ_mode && has_civ) {
            has_pending_set = false;
            pending_set_value = 0.0;
            pending_feed = false;
            applied_seq = seq;
            need_report = true;
            return {Status::Applied, stored_money(value), 1, 0, true};
        }
        has_pending_set = true;
        pending_set_value = stored_money(value);
        pending_feed = first_sync;
        return {Status::Deferred, 0.0, 0, 0, false};
    }

    Outcome on_add(uint32_t epoch, bool elsewhere, uint32_t seq, double delta, bool in_civ_mode, bool has_civ,
                   double cur_balance)
    {
        sync_world(epoch, elsewhere);
        if (elsewhere || epoch == 0 || !asked || !have || seq == 0 || !amount_ok(delta))
            return {};
        if (seq <= accepted_seq)
            return {};
        if (!in_civ_mode || !has_civ) {
            if (pending_ops.size() >= kMaxPendingOps) {
                accepted_seq = seq;
                have = false;
                has_pending_set = false;
                pending_set_value = 0.0;
                pending_ops.clear();
                pending_feed = false;
                need_report = false;
                need_resync = true;
                return {Status::Overflow, 0.0, 0, 0, false};
            }
            pending_ops.push_back(delta);
            accepted_seq = seq;
            return {Status::Deferred, 0.0, 0, 0, false};
        }
        const double base = has_pending_set ? pending_set_value : cur_balance;
        const double next = stored_money(apply_pending(base, pending_ops) + delta);
        const uint32_t sets_n = has_pending_set ? 1u : 0u;
        const uint32_t adds_n = (uint32_t)pending_ops.size() + 1u;
        const bool feed = has_pending_set && pending_feed;
        if (has_pending_set)
            need_report = true;
        has_pending_set = false;
        pending_set_value = 0.0;
        pending_ops.clear();
        pending_feed = false;
        accepted_seq = seq;
        applied_seq = seq;
        return {Status::Applied, next, sets_n, adds_n, feed};
    }

    Outcome flush(bool in_civ_mode, bool has_civ, double cur_balance)
    {
        if (!in_civ_mode || !has_civ || !have || !has_pending())
            return {};
        const double base = has_pending_set ? pending_set_value : cur_balance;
        const double next = apply_pending(base, pending_ops);
        const uint32_t sets_n = has_pending_set ? 1u : 0u;
        const uint32_t adds_n = (uint32_t)pending_ops.size();
        const bool feed = has_pending_set && pending_feed;
        if (has_pending_set)
            need_report = true;
        has_pending_set = false;
        pending_set_value = 0.0;
        pending_ops.clear();
        pending_feed = false;
        applied_seq = accepted_seq;
        return {Status::Applied, next, sets_n, adds_n, feed};
    }
};

// ---- who has a wallet ----
// the host gives guest a wallet: the setting is on, the guest's mod reads MSG_CIV_WALLET (civ minor kMinor or newer, the
// same rev) and it plays the host's Civ world (not another world of its own)
inline bool host_gives(bool setting, bool peer_reads, bool peer_elsewhere) { return setting && peer_reads && !peer_elsewhere; }
// a guest runs its wallet: the setting is on and the host's mod sends wallets (its WELCOME's civ minor)
inline bool guest_runs(bool setting, bool host_reads) { return setting && host_reads; }
// a peer's families say it reads MSG_CIV_WALLET (net::compat::has_minor with the civ family's rev)
inline bool reads_wallet(bool has_families, bool found, uint16_t rev, uint16_t minor, uint16_t my_rev)
{
    return has_families && found && rev == my_rev && minor >= kMinor;
}

// civ.wallet_row: a guest with its own wallet does not take the host's shared Civ money total (shared.cpp MSG_RES id
// 2) nor send its own spending there; its money comes from MSG_CIV_WALLET. Off: the shared total overwrites the wallet.
inline bool guest_takes_shared(bool row_fix, bool wallet) { return !(row_fix && wallet); }

// ---- the stored wallet (record civ.wallet v1 of the per-player store, docs/01-architecture.md#arch-player-store) ----
// v1: i32 money (whole). A reader takes v1 only; another version is kept as it is (player_store.h).
constexpr uint16_t kRecVer = 1;
inline bool stored_ok(uint16_t ver, size_t bytes) { return ver == kRecVer && bytes == 4; }

} // namespace civwallet
