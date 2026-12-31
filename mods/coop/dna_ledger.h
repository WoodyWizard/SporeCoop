// Where shared DNA came from (player request 2026-11-01, BUG-0351: "we get randomly a ton of DNA in
// Cell and Creature"). The pack's DNA is shared by design (docs/03-gameplay.md): the host's game
// pays every gain (its own kills, meals and friends, its pack's, a guest's kill credited to the host's
// avatar, a guest's own gain sent with MSG_DNA_ADD) and sends the total; a guest only saw its total
// jump. The host now tells with each total why it changed (MSG_DNA's optional tail), every machine
// writes `dna: <a> -> <b> cause=<...>` (the monitor's DNA cause ledger) and shows a short, gathered
// notice ("+12 DNA from Bob's hunt"). Portable (no game calls): tests/validate_tests.cpp.
#pragma once

#include <cstdint>
#include <cstdio>
#include <deque>
#include <string>
#include <vector>

#include "i18n.h"

namespace dna_ledger {

enum class Cause : uint8_t {
    Host = 1,   // the host's own game: its avatar's or its pack's kills, meals, friends, goal cards
    Hunt = 2,   // a guest's kill of a host NPC (the game pays it as the host avatar's, npc.cpp)
    Earned = 3, // a guest's own gain, sent to the host (MSG_DNA_ADD)
    Owed = 4,   // guests' gains the host kept while it had no creature, paid now
    Meal = 5,   // Cell: a partner's meals (the shared food of the cell stage; player kPartners: not known which)
};
constexpr uint8_t kPartners = 0xFF;

inline const char* name(Cause c)
{
    switch (c) {
    case Cause::Host: return "host";
    case Cause::Hunt: return "hunt";
    case Cause::Earned: return "earned";
    case Cause::Owed: return "owed";
    case Cause::Meal: return "meal";
    }
    return "?";
}

struct Part {
    Cause cause;
    uint8_t player; // who: 0 the host, a guest's id
    float amount;
    int dna_delta = -1; // BUG-2255: Cell Meal real DNA gain (< 0: not supplied, 0: food only, > 0: +DNA)
};

// `cause=hunt:1+12,host:0+5` (`cause=unknown` without parts: an editor's spending, a total caught up)
inline std::string causes_text(const std::vector<Part>& parts)
{
    if (parts.empty())
        return "unknown";
    std::string s;
    char b[48];
    for (auto& p : parts) {
        snprintf(b, sizeof b, "%s%s:%u%+.0f", s.empty() ? "" : ",", name(p.cause), (unsigned)p.player, p.amount);
        s += b;
    }
    return s;
}

// host: a guest's lethal hit was credited to the host's avatar; the game's DNA for that kill comes in
// the same frame or a little later (the death), so gains within kCreditSec count as that guest's hunt.
// BUG-1713 (CRE-14): FIFO per-kill consuming queue so a Guest's kill cannot steal subsequent Host DNA
// (own kills, social wins, migrations, bone piles) or overwrite another Guest's pending kill in 3-4p.
constexpr double kCreditSec = 2.5;
constexpr size_t kMaxPendingCredits = 16;
struct Credit {
    struct Entry {
        uint8_t player = 0;
        double until = -1;
    };
    uint8_t player = 0; // legacy view of latest entry
    double until = -1;
    std::deque<Entry> entries;

    void prune(double now)
    {
        while (!entries.empty() && now > entries.front().until)
            entries.pop_front();
        if (entries.empty()) {
            player = 0;
            until = -1;
        } else {
            player = entries.front().player;
            until = entries.front().until;
        }
    }

    void kill(uint8_t p, double now)
    {
        prune(now);
        if (p == 0)
            return;
        if (entries.size() >= kMaxPendingCredits)
            entries.pop_front();
        entries.push_back({p, now + kCreditSec});
        player = entries.front().player;
        until = entries.front().until;
    }

    // Called when actor::current() == p already attributed a synchronous kill DNA gain inside on_dna,
    // so the queued credit does not linger to steal Host's next unrelated DNA gain.
    void consume_for(uint8_t p, double now)
    {
        prune(now);
        for (auto it = entries.begin(); it != entries.end(); ++it) {
            if (it->player == p) {
                entries.erase(it);
                break;
            }
        }
        if (entries.empty()) {
            player = 0;
            until = -1;
        } else {
            player = entries.front().player;
            until = entries.front().until;
        }
    }

    // Consuming gain attribution: pops the oldest unexpired Guest kill credit (one kill -> one DNA award).
    Part consume_gain(float amount, double now)
    {
        prune(now);
        if (!entries.empty()) {
            uint8_t p = entries.front().player;
            entries.pop_front();
            if (entries.empty()) {
                player = 0;
                until = -1;
            } else {
                player = entries.front().player;
                until = entries.front().until;
            }
            return {Cause::Hunt, p, amount};
        }
        return {Cause::Host, 0, amount};
    }

    // Non-mutating peek of the front unexpired credit (preserved for read-only callers/tests).
    Part gain(float amount, double now) const
    {
        for (const auto& e : entries)
            if (now <= e.until && e.player != 0)
                return {Cause::Hunt, e.player, amount};
        return {Cause::Host, 0, amount};
    }

    size_t pending() const { return entries.size(); }

    void reset()
    {
        entries.clear();
        player = 0;
        until = -1;
    }
};
inline Credit g_credit; // the host's (npc.cpp sets it, coop.cpp reads it)

// the notices: gains of one source gathered for kGather s, at most one notice per kGap s (a pack that
// kills five animals in a row is one line "+40 DNA ...")
constexpr double kGather = 1.5, kGap = 4.0;
constexpr double kGatherMeals = 15.0; // Cell: a partner eats every few seconds
inline double gather_of(Cause c) { return c == Cause::Meal ? kGatherMeals : kGather; }
class Notices {
public:
    void add(Cause c, uint8_t player, float amount, double now, int dna_delta = -1)
    {
        if (!(amount > 0))
            return;
        for (auto& p : m_open)
            if (p.part.cause == c && p.part.player == player) {
                p.part.amount += amount;
                if (dna_delta >= 0)
                    p.part.dna_delta = (p.part.dna_delta < 0 ? 0 : p.part.dna_delta) + dna_delta;
                return;
            }
        m_open.push_back({{c, player, amount, dna_delta}, now});
    }
    // the gathered gains whose time has come
    std::vector<Part> due(double now)
    {
        std::vector<Part> out;
        if (now - m_last < kGap)
            return out;
        for (size_t i = 0; i < m_open.size();) {
            if (now - m_open[i].since >= gather_of(m_open[i].part.cause)) {
                out.push_back(m_open[i].part);
                m_open.erase(m_open.begin() + i);
            } else
                i++;
        }
        if (!out.empty())
            m_last = now;
        return out;
    }
    void clear() { m_open.clear(); }
    size_t open() const { return m_open.size(); }

private:
    struct Open {
        Part part;
        double since;
    };
    std::vector<Open> m_open;
    double m_last = -1e9;
};

// the notice's text; `who`: the source player's name, `mine`: the source is this player
inline std::string notice_text(const Part& p, const std::string& who, bool mine)
{
    int n = (int)(p.amount + 0.5f);
    char b[256];
    switch (p.cause) {
    case Cause::Hunt:
        if (mine)
            snprintf(b, sizeof b, i18n::tr("+%d DNA from your hunt (paid by the pack)"), n);
        else
            snprintf(b, sizeof b, i18n::tr("+%d DNA from %s's hunt"), n, who.c_str());
        return b;
    case Cause::Earned:
        snprintf(b, sizeof b, i18n::tr("+%d DNA earned by %s"), n, who.c_str());
        return b;
    case Cause::Owed:
        snprintf(b, sizeof b, i18n::tr("+%d DNA your partners earned meanwhile"), n);
        return b;
    case Cause::Host:
        snprintf(b, sizeof b, i18n::tr("+%d DNA shared by %s's pack"), n, who.c_str());
        return b;
    case Cause::Meal: {
        // BUG-2255: never mislabel raw Cell food points (0..1000) as "(DNA)".
        // Pass format via pointer so i18n::tr resolves all 5 languages once i18n.cpp adds the keys.
        if (p.dna_delta > 0) {
            if (p.player == kPartners) {
                const char* fmt = "+%d food (+%d DNA) from your partners' meals";
                snprintf(b, sizeof b, i18n::tr(fmt), n, p.dna_delta);
            } else {
                const char* fmt = "+%d food (+%d DNA) from %s's meals";
                snprintf(b, sizeof b, i18n::tr(fmt), n, p.dna_delta, who.c_str());
            }
        } else {
            if (p.player == kPartners) {
                const char* fmt = "+%d food from your partners' meals";
                snprintf(b, sizeof b, i18n::tr(fmt), n);
            } else {
                const char* fmt = "+%d food from %s's meals";
                snprintf(b, sizeof b, i18n::tr(fmt), n, who.c_str());
            }
        }
        return b;
    }
    }
    snprintf(b, sizeof b, i18n::tr("+%d DNA"), n);
    return b;
}

// whether this machine shows a notice for a part. The host: a guest's hunt (a guest's own gain and
// the owed DNA have their lines already, coop.cpp). A guest: every partner's gain and its own kill
// (its game shows no reward for a kill the host's game paid), not its own forwarded gain.
inline bool worth_a_notice(const Part& p, uint8_t me)
{
    if (!(p.amount >= 1))
        return false;
    if (me == 0)
        return (p.cause == Cause::Hunt || p.cause == Cause::Meal) && p.player != 0;
    if (p.player == me)
        return p.cause == Cause::Hunt;
    return true;
}

} // namespace dna_ledger
