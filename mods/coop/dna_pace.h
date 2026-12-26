// The party evolves at the single-player pace (BUG-0510, player reports 2026-11-03/04: "3-4x too
// much DNA" in Cell and Creature). The party's DNA (Creature) and food (Cell, the cell editor's DNA)
// are one shared total, and every player's kills, meals and friends fed it whole: a party of N grew
// N times faster than the game is tuned for. Now every GAIN that enters the shared total is scaled by
// 1/N, N = the players playing the host's world now (the host and the guests in the host's stage and
// world, min 1); spends are never scaled. Each gain is scaled once, on the machine whose game made it
// (the host for its own game, a guest for its own forwarded gain or meal, with the divisor the host
// announced), so nothing is scaled twice. Rewards the party gets once (a species goal card) are not
// scaled: they do not come N times faster. The host's session setting all.dna_pace (coop.ini [coop]
// dna_pace=1 its default; 0: the full sum, as before 0.7.4) decides for the party (BUG-0510).
// Portable (no game calls): tests/validate_tests.cpp.
#pragma once

#include <algorithm>
#include <cmath>

namespace dna_pace {

// tests: the debug "give N" commands (coop.dna add, coop.pool food) give exactly N (setups of other
// tests); `coop.dna gain` / `coop.pool meal` are the paced game reward
inline bool g_bypass = false;
// the host's choice is the session setting all.dna_pace (settings.h; coop.ini [coop] dna_pace its default)

// the divisor the host announces: N when the pace is on, 1 for the full sum
inline int divisor(bool on, int playing) { return on ? std::clamp(playing, 1, 255) : 1; }

// the share of a gain that enters the shared total; a spend (<= 0) stays whole
inline float share(float amount, int div) { return amount > 0 && div > 1 ? amount / (float)div : amount; }

// integer gains (Cell food points): the remainder is kept for the next one, so N meals of 1 point
// give the shared total 1 point, not 0
struct Carry {
    float rest = 0;
    int take(int amount, int div)
    {
        if (amount <= 0 || div <= 1)
            return amount;
        rest += (float)amount / (float)div;
        int n = (int)std::floor(rest + 1e-4f);
        rest = std::max(0.f, rest - (float)n);
        return n;
    }
    void reset() { rest = 0; }
};

// Pass 3 (CC-31): while Host is away in Own Wallet mode with all.dna_pace on, pace Guest's local evolution bar
// by the last heard party divisor so it matches Host's 1/N bar advance on kDnaAddSoloAway without overshooting
// dna_own::kSetbackMax (1.0f). Spendable wallet DNA still increases by the full `allow`.
inline float solo_away_bar_step(float allow, bool own_wallet, bool pace_on, int pace_heard)
{
    if (!(allow > 0.f) || !own_wallet || !pace_on || pace_heard <= 1)
        return allow;
    return share(allow, std::clamp(pace_heard, 1, 255));
}

} // namespace dna_pace
