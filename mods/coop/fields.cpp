// Replicated state fields of mirrored objects (fields.h, docs/sync-architecture-plan.md#sync-fields).
#include "lifecycle.h"
#include "fields.h"
#include "fixes.h"
#include "player_life.h"

#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <optional>
#include <vector>

#include "fields_wire.h"
#include "game.h"
#include "net/protocol.h"
#include "worldobj.h"

namespace fields {

static const SkHost* H;
static SkMod* M;
static Ctx C;

float read_scale(void* obj) { return game::object_scale(obj); }
void apply_scale(void* obj, float v) { game::set_object_scale(obj, v); }
// 2 %: the detector's tolerance is 12 %; the game's own scales of one species differ by 10-40 %
const Field kScale{F_SCALE, "scale", read_scale, apply_scale, 0.02f};

constexpr double kSendEvery = 0.5;   // host: deltas
constexpr double kRefresh = 4.0;     // host: every value again (an unreliable packet lost, a new mirror)
constexpr double kApplyEvery = 0.25; // guest: mirrors checked against the wanted values
constexpr double kForget = 12.0;     // guest: a value the host stopped sending (its object is gone)

static std::vector<Kind> g_kinds;
static ResolveSlot g_world_slots[256]{};
static std::map<uint8_t, Stats> g_stats;

struct Sent {
    float v;
    double t;
};
// Host deltas are independent even when two serials share the same low bits.
static std::map<uint8_t, std::map<uint64_t, Sent>> g_sent;
// BUG-0422: the values last sent to a departed guest: a newcomer under its id got only the ones that changed since
// BUG-1044: g_stats is keyed by kind id, not player id: a leave of player N erased kind N's statistics (1 = npc, 2 = tribe
// member, ...) and counted them as state of player N. Only g_sent is per player. `coop.fix fields.player_state off`:
// as 0.7.13
static bool g_player_state_fix = true;
COOP_FIX("fields.player_state", "BUG-1044", g_player_state_fix, "fields: a player's leave forgets only that player's sent values, not a kind's statistics");
PLAYER_STATE("fields", [](uint8_t id) { g_sent.erase(id); if (!g_player_state_fix) g_stats.erase(id); },
             [](uint8_t id) -> size_t {
                 auto it = g_sent.find(id);
                 return (it == g_sent.end() ? 0 : it->second.size()) + (g_player_state_fix ? 0 : g_stats.count(id));
             });
static double g_sent_at = 0;

struct Want {
    uint32_t host_id = 0; // full serial for world-object diagnostics, separate from the local slot
    float v;
    double t;   // received
    bool applied = false;
    // the mirror's own value before the first apply: a switch turned off (a lab twin run, after the join
    // applied the host's) gives it back, so the off side is the mirror's own value as before the fix
    Original own;
};
// guest: (kind << 24 | field << 16 | id) -> the host's value
static std::map<uint32_t, Want> g_want;
static double g_apply_at = 0;
static PendingWrites g_writes;

LIFECYCLE_STATE("fields.writes", lifecycle::kSession | lifecycle::kWorld, nullptr,
                [] { g_writes.clear(); }, [] { return g_writes.size(); });

static const Kind* kind_of(uint8_t id)
{
    for (auto& k : g_kinds)
        if (k.id == id)
            return &k;
    return nullptr;
}

static const Field* field_of(const Kind& k, uint8_t fid)
{
    for (int i = 0; i < k.nfields; i++)
        if (k.fields[i].id == fid)
            return &k.fields[i];
    return nullptr;
}

static bool kind_active(const Kind& k) { return !k.active || k.active(); }
// the switch acts on the apply only: the host sends with it off too, so a test can compare the guest's
// own values (`coop.fields list`) with the host's in both runs
static bool kind_on(const Kind& k) { return (!k.on || *k.on) && kind_active(k); }

void init(const SkHost* host, SkMod* mod, const Ctx& ctx)
{
    H = host;
    M = mod;
    C = ctx;
}

bool add_kind(const Kind& k)
{
    if (kind_of(k.id) || !k.fields || k.nfields <= 0 || k.nfields > fields_wire::kMaxFields || !k.each || !k.mirror)
        return false;
    for (int i = 0; i < k.nfields; i++)
        if (!k.fields[i].read || !k.fields[i].apply) // the rule: a field without an apply is not a field
            return false;
    g_kinds.push_back(k);
    return true;
}

bool add_world_kind(const Kind& k, ResolveSlot resolve)
{
    if (!resolve || k.nfields != 1 || !k.fields || k.fields[0].id != F_SCALE || !add_kind(k))
        return false;
    g_world_slots[k.id] = resolve;
    return true;
}

static bool is_host() { return C.sess && C.sess->connected() && C.sess->role() == net::Role::Host; }
static bool is_guest() { return C.sess && C.sess->connected() && C.sess->role() == net::Role::Client; }

static void host_tick(double now)
{
    if (now - g_sent_at < kSendEvery)
        return;
    g_sent_at = now;
    for (const Kind& k : g_kinds) {
        if (!kind_active(k))
            continue;
        struct Obj {
            uint32_t id;
            std::vector<float> v;
        };
        struct Acc {
            const Kind* k;
            std::vector<Obj> objs;
            wobj::ScaleCensus census;
        } acc{&k, {}, {}};
        k.each(
            [](uint16_t id, void* obj, void* u) {
                auto* a = (Acc*)u;
                if (!obj)
                    return;
                const bool world = g_world_slots[a->k->id] != nullptr;
                if (world)
                    a->census.observe(id);
                if (a->objs.size() >= 4000)
                    return;
                Obj o{world ? game::object_serial(obj) : id, {}};
                for (int i = 0; i < a->k->nfields; i++)
                    o.v.push_back(a->k->fields[i].read(obj));
                a->objs.push_back(std::move(o));
            },
            &acc);
        for (auto& p : C.sess->players()) {
            if (p.id == 0 || (C.in_place && !C.in_place(p.id)))
                continue;
            auto& sent = g_sent[p.id];
            fields_wire::Batch b;
            std::optional<wobj::ScaleRows> scales;
            if (g_world_slots[k.id])
                scales.emplace(k.id, F_SCALE);
            b.kind = k.id;
            for (int i = 0; i < k.nfields; i++)
                b.fids.push_back(k.fields[i].id);
            for (auto& o : acc.objs) {
                auto sent_key = [&](int i) {
                    return (uint64_t(o.id) << 32) | key(k.id, k.fields[i].id, 0);
                };
                bool any = false;
                for (int i = 0; i < k.nfields && !any; i++) {
                    auto it = sent.find(sent_key(i));
                    any = it == sent.end() || now - it->second.t >= kRefresh ||
                          fields_wire::differs(it->second.v, o.v[i], k.fields[i].tol * 0.5f);
                }
                if (!any)
                    continue;
                if (scales)
                    scales->append(o.id, o.v[0], acc.census);
                else {
                    b.ids.push_back(uint16_t(o.id));
                    b.vals.insert(b.vals.end(), o.v.begin(), o.v.end());
                }
                for (int i = 0; i < k.nfields; i++)
                    sent[sent_key(i)] = {o.v[i], now};
            }
            auto send = [&](const fields_wire::Batch& rows) {
                if (rows.ids.empty())
                    return;
                for (auto& w : fields_wire::encode(rows))
                    C.sess->send_unreliable_to(p.id, net::MSG_FIELDS, w);
                g_stats[k.id].sent += (uint32_t)rows.ids.size();
            };
            if (scales) {
                send(scales->normal);
                send(scales->collisions);
            } else
                send(b);
        }
    }
    for (auto it = g_sent.begin(); it != g_sent.end();) { // guests that left
        bool present = false;
        for (auto& p : C.sess->players())
            present |= p.id == it->first;
        it = present ? std::next(it) : g_sent.erase(it);
    }
}

// Re-resolve both sides after the frame. Engine setters can themselves unbind a mirror.
void apply_field(uint32_t key, const game::LiveRef& target)
{
    auto it = g_want.find(key);
    if (it == g_want.end() || H->time_seconds() - it->second.t > kForget)
        return;
    uint8_t kid = key >> 24, fid = (key >> 16) & 0xFF;
    uint16_t id = key & 0xFFFF;
    const Kind* k = kind_of(kid);
    const Field* f = k ? field_of(*k, fid) : nullptr;
    if (!f || !kind_active(*k) || k->mirror(id) != target.p)
        return;
    Want& w = it->second;
    void* obj = target.p;
    if (!kind_on(*k)) {
        if (w.own.matches(obj)) {
            const float original = w.own.value;
            w.own = {};
            w.applied = false;
            f->apply(obj, original);
        }
        return;
    }
    const float cur = f->read(obj);
    const float wanted = w.v;
    if (!fields_wire::differs(cur, wanted, f->tol))
        return;
    w.own.remember(target, cur);
    if (w.applied)
        g_stats[kid].reapplied++;
    g_stats[kid].applied++;
    w.applied = true;
    f->apply(obj, wanted);
    if (!game::alive(target))
        return;
    const float actual = f->read(obj);
    if (fields_wire::differs(actual, wanted, f->tol)) {
        Stats& st = g_stats[kid];
        if (!st.differ && !st.reapplied)
            H->log(M, SK_WARN, "fields: %s %u %s: applied %.3f, the game reads %.3f", k->name, id, f->name,
                   wanted, actual);
        st.differ++;
    }
}

static void drain_fields(void* ticket)
{
    g_writes.drain(ticket, game::mode_id(), [](uint32_t key, const game::LiveRef& ref) {
        if (is_guest() && !game::leaving_stage())
            apply_field(key, ref);
    }, H->time_seconds);
}

static void guest_tick(double now)
{
    if (now - g_apply_at < kApplyEvery)
        return;
    g_apply_at = now;
    for (auto& [k, s] : g_stats)
        s.pending = s.checked = s.differ = 0;
    for (auto it = g_want.begin(); it != g_want.end();) {
        if (now - it->second.t > kForget) {
            it = g_want.erase(it);
            continue;
        }
        uint8_t kid = it->first >> 24, fid = (it->first >> 16) & 0xFF;
        uint16_t id = it->first & 0xFFFF;
        const Kind* k = kind_of(kid);
        const Field* f = k ? field_of(*k, fid) : nullptr;
        Stats& st = g_stats[kid];
        if (!f || !kind_active(*k)) {
            ++it;
            continue;
        }
        void* obj = k->mirror(id);
        bool write = false;
        if (!kind_on(*k))
            write = it->second.own.matches(obj);
        else if (!obj)
            st.pending++;
        else {
            st.checked++;
            write = fields_wire::differs(f->read(obj), it->second.v, f->tol);
        }
        if (write)
            g_writes.request(it->first, game::live_ref(obj), game::mode_id(), H->run_outside_frame, drain_fields);
        ++it;
    }
}

void tick(double now)
{
    if (is_host())
        host_tick(now);
    else if (is_guest())
        guest_tick(now);
}

// BUG-1043: every received value under 0.001 was dropped: a host member that put its tool down (tool 0) or starved
// (hunger 0) kept its last tool / hunger on the guests' mirrors. Now each field's own range (Field::lo / hi).
// BUG-1043: validate received field values against each field's own range (0 is valid for tool type, hunger, etc.).
void on_message(uint8_t type, uint8_t from, net::Reader& r)
{
    if (type != net::MSG_FIELDS || !is_guest() || from != 0)
        return;
    fields_wire::Batch b;
    if (!fields_wire::decode(r, b))
        return;
    const Kind* k = kind_of(b.kind);
    if (!k)
        return;
    double now = H->time_seconds();
    size_t nf = b.fids.size();
    auto resolve = g_world_slots[k->id];
    for (size_t j = 0; j < b.ids.size(); j++) {
        uint32_t host_id = b.ids[j];
        int slot = resolve ? wobj::scale_slot(b, j, resolve, &host_id) : b.ids[j];
        if (slot < 0)
            continue;
        for (size_t i = 0; i < nf; i++) {
            const Field* f = field_of(*k, resolve && b.fids[i] == wobj::kExactScale ? F_SCALE : b.fids[i]);
            float v = b.vals[j * nf + i];
            // BUG-1043: the field's own range (a tool type 0 or a hunger 0 is a value)
            if (!f || !fields_wire::sane(v, f->lo, f->hi))
                continue;
            auto& w = g_want[key(k->id, f->id, uint16_t(slot))];
            if (fields_wire::differs(w.v, v, 1e-4f))
                w.applied = false;
            w.host_id = host_id;
            w.v = v;
            w.t = now;
        }
    }
    g_stats[k->id].received += (uint32_t)b.ids.size();
}

void forget_id(uint8_t kind, uint16_t id)
{
    // BUG-1856: Drop cached wanted values for a mirror object (e.g. after GrowUp) so stale values are not reapplied.
    forget_values(g_want, kind, id);
}

void on_world_change()
{
    g_writes.clear();
    g_want.clear();
    g_sent.clear();
}
// C2 (BUG-1141): a world that was open changed or closed (world_id.h; not an editor visit, decision 2)
LIFECYCLE_HOOK("fields.world", lifecycle::kWorldChange, -86, [](const lifecycle::Ctx& c) { if (c.from_stage >= 0) on_world_change(); }, false);

void on_session_end()
{
    g_writes.clear();
    g_want.clear();
    g_sent.clear();
}
LIFECYCLE_HOOK("fields.session", lifecycle::kSessionEnd, -86, [](const lifecycle::Ctx&) { on_session_end(); }, false); // C2 (BUG-1141): end_session

Stats stats(uint8_t kind) { return g_stats[kind]; }

std::string list(const char* kind_name)
{
    const Kind* k = nullptr;
    for (auto& x : g_kinds)
        if (!strcmp(x.name, kind_name))
            k = &x;
    if (!k)
        return std::string("no kind ") + kind_name + "\n";
    std::string s;
    char b[160];
    if (is_host()) { // the owner's objects: the game's own values
        struct Acc {
            const Kind* k;
            std::string* s;
        } a{k, &s};
        k->each(
            [](uint16_t id, void* obj, void* u) {
                auto* a = (Acc*)u;
                if (a->s->size() > 60000)
                    return;
                char b[160];
                uint32_t host_id = g_world_slots[a->k->id] ? game::object_serial(obj) : id;
                int n = snprintf(b, sizeof b, "obj %s %u", a->k->name, host_id);
                for (int i = 0; i < a->k->nfields && n > 0 && n < 120; i++)
                    n += snprintf(b + n, sizeof b - n, " %s=%.3f", a->k->fields[i].name, a->k->fields[i].read(obj));
                *a->s += std::string(b) + "\n";
            },
            &a);
        return s;
    }
    // a guest: every id it has a value of, its mirror's value read from the game and the host's
    for (auto& [key, w] : g_want) {
        if ((key >> 24) != k->id || s.size() > 60000)
            continue;
        const Field* f = field_of(*k, (key >> 16) & 0xFF);
        void* obj = k->mirror(key & 0xFFFF);
        if (!f)
            continue;
        snprintf(b, sizeof b, "obj %s %u %s=%.3f host=%.3f\n", k->name, w.host_id, f->name, obj ? f->read(obj) : -1.f, w.v);
        s += b;
    }
    return s;
}

std::string status()
{
    std::string s;
    char b[256];
    for (auto& k : g_kinds) {
        Stats st = g_stats[k.id];
        std::string names;
        for (int i = 0; i < k.nfields; i++)
            names += std::string(i ? "," : "") + k.fields[i].name;
        snprintf(b, sizeof b, "fields %s (kind %u, %s): on=%d active=%d sent=%u received=%u applied=%u reapplied=%u "
                 "pending=%u checked=%u differ=%u\n", k.name, k.id, names.c_str(), (!k.on || *k.on) ? 1 : 0,
                 (!k.active || k.active()) ? 1 : 0, st.sent, st.received, st.applied, st.reapplied, st.pending,
                 st.checked, st.differ);
        s += b;
    }
    snprintf(b, sizeof b, "fields wanted=%zu\n", g_want.size());
    return s + b;
}

} // namespace fields
