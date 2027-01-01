// Cell: what the cells do to each other (the guest's acts on the host's pool, the game's damage, poison, electric,
// bite, chunk, kill, break, destroy and eat hooks, the food that comes in, the own cell's finite probes, the
// collision pairs); moved out of cellsync.cpp (C8 of 0.7.15, BUG-1183).
#include "cellsync_internal.h"
#include "wire/cell.h"
#include "cell_rivals_logic.h"
#include "own_progress.h"
#include "party_difficulty.h"
#include "rivals.h"
#include "net/compat.h"
#include "modsdk_hooks.h"

namespace cellsync {
bool is_pvp_puppet_damageable(uint8_t* c);
bool mirror_cloud_owner(uint32_t hidx, uint8_t* out_owner);
void rivals_report_pvp_kill(uint8_t killer, const net::Vec3& pos, float scale, int victim_level, uint8_t cause = 0);
int rivals_reported_food(uint8_t id);
void rivals_hint_declare_war(int target_id);
bool rivals_wscale_puppet_unsafe(uint8_t* pup);
bool rivals_peer_scale_diverged(uint8_t peer_id, float peer_scale_override = 0.f);
void note_avatar_hurt();
extern int g_local_loot_depth;
bool is_recent_goldie(uint8_t* c, uint32_t idx);
void note_guest_local_break(uint8_t* c);
bool cell_singletons_ready();
bool avatar_mating_locked(uint8_t* a);
extern bool g_fix_spawn_invuln;
bool avatar_invulnerable(uint8_t* a);
}

// BUG-0899 & VA-P1-09: Cell_IsDamageable (0xE52940, custom ESI = cell*, bool in AL) rejects puppets because they
// share the avatar's resource (ai.type == 0) while having idx != avatar_idx. Scope the puppet override strictly
// to local avatar PvP paths (h_Pair, h_ExecInter, h_Bite, h_Spike, h_Zap, avatar StepAI) via a callguard depth
// counter so NPC electric cells (sFindZapTargets 0xE690C6) and AI targeting (0xE71052) never zap War/FF puppets.
extern "C" {
int cell_ff_damageable_depth = 0;
void* cell_o_IsDamageable = nullptr;
bool __cdecl cell_puppet_damageable(uint8_t* c) { return cellsync::is_pvp_puppet_damageable(c); }
void __cdecl cell_ff_scope_enter() { cell_ff_damageable_depth++; }
void __cdecl cell_ff_scope_exit()
{
    if (cell_ff_damageable_depth > 0)
        cell_ff_damageable_depth--;
}
void cell_h_IsDamageable();
}
CALL_GUARD_DEPTH("cell.ff_damageable_depth", cell_ff_damageable_depth);
__asm__(".text\n"
        ".globl _cell_h_IsDamageable\n"
        "_cell_h_IsDamageable:\n"
        "  cmpl $0, _cell_ff_damageable_depth\n"
        "  jle 1f\n"
        "  pushl %ecx\n"
        "  pushl %edx\n"
        "  pushl %esi\n"
        "  call _cell_puppet_damageable\n"
        "  addl $4, %esp\n"
        "  popl %edx\n"
        "  popl %ecx\n"
        "  testb %al, %al\n"
        "  jz 1f\n"
        "  movl $1, %eax\n"
        "  ret\n"
        "1:\n"
        "  jmp *_cell_o_IsDamageable\n");

namespace cellsync {

// ---------------- guest -> host: what our avatar did to a cell of the host's pool ----------------
void send_act(uint32_t hidx, uint8_t kind, uint8_t arg, int food, bool plant)
{
    uint32_t meal = (own_progress::active() || rivals_active()) ? 0 : g_meals.sent(food); // BUG-1707 (CELL-05)
    wire::cell::Eat msg;
    msg.idx = hidx;
    msg.has_detail = true;
    msg.kind = kind;
    msg.arg = arg;
    msg.food = food;
    msg.plant = plant;
    msg.has_meal = true;
    msg.meal = meal; // the meal number the host echoes in its total (BUG-0051)
    net::Writer w;
    msg.write(w);
    C.sess->send_reliable_to(0, net::MSG_CELL_EAT, w);
    static const char* kinds[] = {"gone", "kill", "break", "shrink"};
    trace::ev("eat", kind == ACT_GONE ? "sent gone" : kind == ACT_SHRINK ? "sent shrink" : "sent kill", "sent %s c%u food=%d %s meal=%u", kinds[kind % 4], hidx,
              food, plant ? "plant" : "meat", meal);
}

void flush_food()
{
    if (!g_pend_food)
        return;
    if (is_guest() && !own_progress::active() && !rivals_active()) { // BUG-1707 (CELL-05)
        uint32_t meal = g_meals.sent(g_pend_food);
        wire::cell::FoodGuest fg;
        fg.amount = g_pend_food;
        fg.plant = g_pend_plant;
        fg.has_meal = true;
        fg.meal = meal;
        net::Writer w;
        fg.write(w);
        C.sess->send_reliable_to(0, net::MSG_CELL_FOOD, w);
        trace::ev("eat", "sent food", "sent food +%d %s meal=%u (no host cell with it)", g_pend_food,
                  g_pend_plant ? "plant" : "meat", meal);
    }
    g_pend_food = 0;
}

// the host index of a mirror (guest), 0 when the cell is not one
static uint32_t mirror_key(uint8_t* c)
{
    if (!c || !is_guest())
        return 0;
    auto it = g_host_of.find(F<uint32_t>(c, 0));
    return it != g_host_of.end() ? it->second : 0;
}

// ---------------- hooks ----------------
NoAttack_t& o_NoAttack_ptr();
DamageCell_t o_DamageCell;

// BUG-1008: a guest's hit that kills a host NPC (a mouth's last chunk, type 6, or a hit the game's path did not take)
// kills it in the name of the guest's puppet (KillCell's killer: its species alert 0xE71F00 turns on the puppet, not
// on the host's cell), and a hit on a dead cell is refused (a second KillCell). Off: the host's avatar is the killer.
bool g_fix_chunk_killer = true;
COOP_FIX("cell.chunk_killer", "BUG-1008", g_fix_chunk_killer, "cell: a guest's lethal hit (a mouth chunk) on a host NPC kills it in the name of the guest's puppet, and a dead cell refuses the hit");

// guest: our cell bit the host's cell <hidx> (its mirror here): the host applies it (MSG_CELL_HIT)
void send_hit(uint32_t hidx, int dmg, int type)
{
    wire::cell::Hit msg;
    msg.idx = hidx;
    msg.dmg = (uint8_t)std::max(0, std::min(dmg, 255));
    msg.type = (uint8_t)type;
    net::Writer w;
    msg.write(w);
    C.sess->send_reliable_to(0, net::MSG_CELL_HIT, w);
    g_n.hits_sent++;
    trace::ev("bite", "sent", "sent c%u dmg=%d type=%d", hidx, dmg, type);
}

// BUG-0716 (class BUG-0428): a guest's poison part hurt nothing. Its clouds (0xE76660, made by the poison step
// 0xE76880 for the avatar) are cells its own game simulates: the guest's visibility step 0xE78C00 destroyed each
// in the frame it was made (a poison cell outside the active area: a guest has no active tiles of its own; lab
// 20261108-042625: 101 of 101), and kept alive they met no mirror (lab 20261108-043126). On the host the guest's
// cell is a puppet without AI, so its game ran no poison step for it. Now the host runs the game's own poison
// step (`SporeCoop::Cell_PoisonStep`, ESI = the cell) for every partner's puppet once per cell step, with the
// puppet as the game's avatar for the call (as the NoAttack hook lends it): the clouds come from the puppet's
// parts (the partner's creation), carry +0x110 (the player's), hurt the host's creatures through the game and are
// mirrored to the guests like any cell. The other attackers of a mirror on a guest stay dropped: another
// mirror (the host simulates the pair) and a partner's puppet (its owner's game sends its hits); `coop.pool`
// counts them (`foreign_hits=<mirror>/<puppet>/<other>`, BUG-0716).
uintptr_t a_PoisonStep;
static void poison_step(uint8_t* cell, float dt) // custom convention: ESI = cell, stack float dt, caller pops
{
    uint32_t bits;
    memcpy(&bits, &dt, 4);
    uintptr_t fn = a_PoisonStep;
    __asm__ volatile("pushl %%esi\n\t"
                     "movl %%edi, %%esi\n\t"
                     "pushl %%eax\n\t"
                     "call *%%ebx\n\t"
                     "addl $4, %%esp\n\t"
                     "popl %%esi\n\t"
                     : "+a"(bits)
                     : "b"(fn), "D"(cell)
                     : "ecx", "edx", "memory", "cc");
}
// BUG-0799: a knocked-out cell (held at hp 1, invulnerable, see go_down) still made poison clouds: the game's poison
// step 0xE68630 asks only for a live cell (hp 1 is alive), so the host's own knocked-out avatar made its clouds, and
// the host ran puppet_poison for a knocked-out guest's puppet (its hp is pinned, it looks alive); the clouds hurt and
// killed NPCs for the 10 s and the kills counted as that player's. Now a knocked-out cell makes no clouds: the host's
// own (h_Cloud refuses its avatar's while g_downed) and a knocked-out partner's (no poison step for its puppet).
// BUG-0799 (cell.ko_no_poison retired in 0.8.15): a knocked-out cell makes no poison clouds.
bool guest_knocked_out(uint32_t from);
static std::vector<uint32_t> g_puppet_poison_vfx; // P0-06: puppet cell indices with +0x1AC active in this SimUpdate
LIFECYCLE_STATE(
    "cell.puppet_poison_vfx", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_puppet_poison_vfx.clear(); },
    []() -> size_t { return g_puppet_poison_vfx.size(); });

void puppet_poison_reassert()
{
    if (!in_cell() || g_puppet_poison_vfx.empty())
        return;
    for (uint32_t idx : g_puppet_poison_vfx) {
        uint8_t* pc = modes::cell_at(idx);
        if (pc && modes::cell_is_puppet(pc) && skg::readable(pc, 0x1AD) &&
            !F<uint8_t>(pc, kDead) && !F<uint8_t>(pc, kDying))
            F<uint8_t>(pc, 0x1AC) = 1;
    }
}

// P0-07: FreeAttachment (verified EP1 0x00E59200, cdecl void(uint32_t att_handle), plain ret 0x00E59258).
// Cleans up sAttach glue-locks (+0x168/+0x36C/+0x370) on early returns in chunk/eat/swallow and in go_down().
uintptr_t a_FreeAttachment;

static void free_attachment_handle(uint32_t h)
{
    if (h && a_FreeAttachment && in_cell())
        skg::cdecl_call<void>(a_FreeAttachment, h);
}

static void detach_child_slot(uint8_t* c, uint32_t other_id, bool match_any)
{
    if (!c || !skg::readable(c, 0x374))
        return;
    const uint32_t h370 = F<uint32_t>(c, 0x370);
    const uint32_t parent_id = F<uint32_t>(c, 0x36C);
    if (!cell_logic::should_free_child_attachment(h370, parent_id, other_id, match_any))
        return;
    if (parent_id) {
        if (uint8_t* parent = modes::cell_at(parent_id);
            parent && skg::readable(parent, 0x16C) && F<uint32_t>(parent, 0x168) == h370)
            F<uint32_t>(parent, 0x168) = 0;
    }
    free_attachment_handle(h370);
    F<uint32_t>(c, 0x370) = 0;
    F<uint32_t>(c, 0x36C) = 0;
}

void detach_cell_attachments(uint8_t* c)
{
    if (!c || !in_cell() || !skg::readable(c, 0x374))
        return;
    if (uint32_t h168 = F<uint32_t>(c, 0x168); h168 != 0) {
        F<uint32_t>(c, 0x168) = 0;
        free_attachment_handle(h168);
    }
    detach_child_slot(c, 0, true);
}

void detach_pair_attachments(uint8_t* e, uint8_t* v)
{
    if (!in_cell())
        return;
    const uint32_t eid = (e && skg::readable(e, 4)) ? F<uint32_t>(e, 0) : 0;
    const uint32_t vid = (v && skg::readable(v, 4)) ? F<uint32_t>(v, 0) : 0;
    if (e && skg::readable(e, 0x16C)) {
        if (uint32_t h168 = F<uint32_t>(e, 0x168); h168 != 0) {
            F<uint32_t>(e, 0x168) = 0;
            free_attachment_handle(h168);
        }
    }
    if (v && skg::readable(v, 0x16C)) {
        if (uint32_t h168 = F<uint32_t>(v, 0x168); h168 != 0) {
            F<uint32_t>(v, 0x168) = 0;
            free_attachment_handle(h168);
        }
    }
    if (e)
        detach_child_slot(e, vid, vid == 0);
    if (v)
        detach_child_slot(v, eid, eid == 0);
}

void puppet_poison(float dt)
{
    g_puppet_poison_vfx.clear();
    uint8_t* g = G();
    bool host = is_host();
    // BUG-1649: in Cell Rivals (or FF) while Host is in Editor or diverged (guest in g_solo),
    // run puppet poison clouds locally for live peer puppets at compatible scale so G1 <-> G2 poison works.
    bool guest_solo = is_guest() && g_solo && (rivals_active() || cell_ff_on());
    if (!a_PoisonStep || (!host && !guest_solo) || !in_cell() || !g || !(dt > 0.f) || dt > 1.f)
        return;
    uint8_t my_id = (C.sess && C.sess->connected()) ? C.sess->my_id() : 0;
    for (int id = 0; id < 4; id++) {
        if (id == (int)my_id)
            continue;
        if (host && id == 0)
            continue;
        uint8_t* pc = puppet_cell(id);
        if (!pc || F<uint8_t>(pc, kDead) || F<uint8_t>(pc, kDying) || !F<uint32_t>(pc, kModelKey))
            continue;
        if (rivals_wscale_puppet_unsafe(pc))
            continue; // EARLY-15: skip poison clouds from a rival whose world_scale diverged into local pool
        if (guest_knocked_out((uint32_t)id)) {
            g_n.ko_clouds_blocked++; // BUG-0799: a knocked-out partner's cell makes no clouds
            continue;
        }
        uint32_t& av = F<uint32_t>(g, 0x411C);
        uint32_t keep = av;
        size_t mark = game::swap_open(game::swap_undo_u32, &av, keep, "cell avatar index (puppet poison)"); // BUG-0110
        av = F<uint32_t>(pc, 0);
        poison_step(pc, dt);
        av = keep;
        game::swap_close(mark);
        if (skg::readable(pc, 0x1AD) && F<uint8_t>(pc, 0x1AC) != 0)
            g_puppet_poison_vfx.push_back(F<uint32_t>(pc, 0));
        g_n.puppet_poison_steps++;
    }
}
// BUG-0958: a partner's poison clouds hurt and knocked out another player's cell while friendly fire was off (lab
// 20261112-070110, -062128): the host's game makes every player's clouds (its own avatar's, and a guest's through
// puppet_poison, BUG-0716) and they are mirrored to the guests like any cell; a guest's own game then ran the cloud
// mirror's contact with its own cell (DamageCell, victim = the avatar), and the host's game the contact of a guest's
// cloud with the host's avatar. Now, with friendly fire off and outside Rivals, DamageCell of a player's own cell by a
// partner's poison cloud is refused: on a guest a mirror the host marks as a player's product (state flag 4, +0x110),
// on the host a cloud its game made for a partner's puppet (noted in h_Cloud). The own clouds and the NPCs' are as
// before. Friendly fire on or Rivals: as 0.7.12. `coop.fix cell.partner_poison off`: as 0.7.12.
bool g_fix_partner_poison = true;
COOP_FIX("cell.partner_poison", "BUG-0958", g_fix_partner_poison, "cell: with friendly fire off a partner's poison clouds do not hurt a player's cell");
std::unordered_map<uint32_t, uint8_t> g_partner_clouds; // host: cells its game made as clouds of a partner's puppet -> its id
// BUG-1513 (CELL-13 of the external audit of 0.7.15.5): the host makes a guest's clouds (puppet_poison, +0x110) and
// mirrors them to every guest, the owner too, as "a player's product" (flag 4); the owner's DamageCell spared its cell
// from such a mirror only while players do not hurt each other, so with friendly fire on (or Rivals) a guest's OWN
// clouds (their mirrors: its local cloud is culled at once) hurt and knocked out its own cell. On: the host notes each
// cloud's player and marks the clouds of the guest it sends to (state flag 8, an older guest ignores the bit); the guest
// never takes damage from its own. Off (`coop.fix cell.own_cloud off`): 0.7.16.1.
bool g_fix_own_cloud = true;
COOP_FIX("cell.own_cloud", "BUG-1513", g_fix_own_cloud,
         "cell: a player's own poison clouds never hurt its own cell (with friendly fire on they did, on a guest)");
unsigned g_own_cloud_refused; // tests (BUG-1513): own clouds' hits refused on this guest
char g_own_hit_last[160] = "-";                // tests: the last hit our cell took (attacker kind, origin, type)
uint32_t g_own_hits_n;                         // tests (BUG-1243): DamageCell calls on our own cell by another cell
bool players_hurt_each_other()
{
    return settings::on(settings::kFriendlyFire) || rivals_active() || pfind::g_test_rivals;
}

// BUG-0899: extend all.friendly_fire to Cell stage direct combat (bites, mouth chunks, spikes, electric, breaks).
bool g_fix_cell_ff = true;
COOP_FIX("cell.friendly_fire", "BUG-0899", g_fix_cell_ff,
         "cell: with all.friendly_fire on, players' cells can hurt each other (bites, spikes, electric)");
static double g_pvp_last_hit[8];

bool cell_ff_on() { return g_fix_cell_ff && players_hurt_each_other(); }

bool can_pvp_hurt(int target_id)
{
    if (!C.sess || !C.sess->connected() || target_id < 0 || target_id >= 8 || target_id == (int)C.sess->my_id())
        return false;
    bool cr = rivals_active();
    bool war = cr && rivals::at_war(C.sess->my_id(), (uint8_t)target_id);
    return cell_rivals_logic::can_pvp_damage(cr, war, cell_ff_on());
}

bool can_pvp_any()
{
    if (!C.sess || !C.sess->connected())
        return false;
    if (!rivals_active())
        return cell_ff_on();
    uint8_t me = C.sess->my_id();
    for (const auto& p : C.sess->players())
        if (p.id != me && rivals::at_war(me, p.id))
            return true;
    return false;
}

void cell_ff_sync_flag()
{
    // VA-P1-09: never enable cell_ff_damageable_depth globally; clear any stray depth outside Cell.
    if (!in_cell() || !C.sess || !C.sess->connected())
        cell_ff_damageable_depth = 0;
}

void pvp_reset()
{
    memset(g_pvp_last_hit, 0, sizeof g_pvp_last_hit);
    cell_ff_damageable_depth = 0;
}

void cell_ff_install_hook()
{
    if (uintptr_t a = H->sym("SporeCoop::Cell_IsDamageable"))
        H->hook_create(M, (void*)a, (void*)&cell_h_IsDamageable, &cell_o_IsDamageable);
}

bool is_pvp_puppet_damageable(uint8_t* c)
{
    if (!c || !in_cell() || !modes::cell_is_puppet(c))
        return false;
    if (F<uint8_t>(c, kDead) || F<uint8_t>(c, kDying) || F<int>(c, kHp) <= 0)
        return false;
    int owner = C.puppet_owner ? C.puppet_owner(c) : -1;
    if (owner < 0 || owner >= 8)
        return false;
    if (!can_pvp_hurt(owner))
        return false;
    if (rivals_wscale_puppet_unsafe(c))
        return false; // BUG-1807 (GD-05): symmetric scale-divergence block on both Host and Guest
    if (!rivals_active()) {
        auto ko = g_ko.find(owner);
        if (ko != g_ko.end() && ko->second.state == KO_OUT)
            return false;
    }
    return true;
}

bool send_pvp_hit(int target_id, int dmg, int type)
{
    if (rivals_active())
        return rivals_send_pvp_hit(target_id, dmg, type, false);
    if (!cell_ff_on() || !in_cell() || !C.sess || !C.sess->connected() || g_downed)
        return false;
    if (target_id < 0 || target_id >= 8 || target_id == (int)C.sess->my_id())
        return false;
    auto ko = g_ko.find(target_id);
    if (ko != g_ko.end() && ko->second.state == KO_OUT)
        return false;
    double now = H->time_seconds();
    if (!cell_logic::pvp_hit_ready(now, g_pvp_last_hit[target_id]))
        return false;
    g_pvp_last_hit[target_id] = now;
    // BUG-1955: host hits bypass the relay, so apply the same Together cap at the sender.
    int d = cell_logic::pvp_ff_damage(dmg);
    wire::cell::Hit msg;
    msg.dmg = (uint8_t)d;
    msg.type = (uint8_t)type;
    net::Writer w;
    if (is_host()) {
        msg.idx = wire::cell::kHostHitSentinel;
        msg.has_attacker = true;
        msg.attacker = 0; // BUG-1685: attacker ID (host = 0) so victim excludes killer from proximity auto-revive
        msg.write(w);
        C.sess->send_reliable_to((uint8_t)target_id, net::MSG_CELL_HIT, w);
    } else {
        msg.idx = cell_logic::encode_pvp_target((uint8_t)target_id);
        msg.write(w);
        C.sess->send_reliable_to(0, net::MSG_CELL_HIT, w);
    }
    g_n.pvp_out++;
    trace::ev("pvp", "sent", "cell hit player %d dmg=%d type=%d", target_id, d, type);
    return true;
}

std::string cell_ff_status()
{
    char b[160];
    snprintf(b, sizeof b, "cell_ff: on=%d fix=%d pvp_out=%u pvp_in=%u pvp_relayed=%u pvp_refused=%u\n",
             (int)cell_ff_on(), (int)g_fix_cell_ff, g_n.pvp_out, g_n.pvp_in, g_n.pvp_relayed, g_n.pvp_refused);
    return b;
}
static bool own_product(uint8_t* att) { return att && att != avatar() && F<uint8_t>(att, 0x110) && !modes::cell_is_puppet(att); }
static void note_foreign_hit(uint8_t* att)
{
    if (!att || att == avatar())
        return;
    if (g_host_of.count(F<uint32_t>(att, 0)))
        g_n.foreign_mirror++;
    else if (modes::cell_is_puppet(att))
        g_n.foreign_puppet++;
    else
        g_n.foreign_other++;
}

// tests (BUG-0716): the poison clouds our avatar's poison part makes (0xE76660, cdecl void(cell* maker, int size, ...))
Cloud_t o_Cloud;
// host/guest (BUG-0799, BUG-1649): a partner's puppet whose player is knocked out
static bool ko_puppet(uint8_t* c)
{
    if (!modes::cell_is_puppet(c))
        return false;
    if (C.puppet_owner) {
        int po = C.puppet_owner(c);
        if (po >= 0)
            return guest_knocked_out((uint32_t)po);
    }
    for (int id = 0; id < 8; id++)
        if (puppet_cell(id) == c)
            return guest_knocked_out((uint32_t)id);
    return false;
}
bool g_test_no_own_cloud = false; // tests (BUG-0892): our own avatar makes no cloud (a partner's puppet does)
// BUG-1508 (CELL-6 of the external audit of 0.7.15.5): puppet_poison lends a partner's puppet the avatar index for its
// poison step, so inside that step avatar() is the puppet: the knocked-out check `g_downed && maker == avatar()` refused
// every live partner's cloud for the 10 s of the HOST's knockout (counted as ko_clouds_blocked), and clouds_made counted
// the partners' clouds as ours. On: a puppet maker is never "our avatar" there (a knocked-out partner's puppet stays
// refused by ko_puppet). Off (`coop.fix cell.ko_partner_clouds off`): 0.7.16.1.
static bool g_fix_ko_partner_clouds = true;
COOP_FIX("cell.ko_partner_clouds", "BUG-1508", g_fix_ko_partner_clouds,
         "cell: the partners' poison clouds go on while the host's own cell is knocked out (they were all refused)");
unsigned g_partner_clouds_while_down; // tests: partners' clouds made in the host's game while the host was knocked out
static bool our_avatar_cloud(uint8_t* maker)
{
    return maker && maker == avatar() && !(g_fix_ko_partner_clouds && modes::cell_is_puppet(maker));
}
void SK_CDECL h_Cloud(uint8_t* maker, int size, void* at)
{
    // VA-P1-08: Host mirrors already replicate Host NPC poison clouds via MSG_CELL_STATE; never let a Guest
    // mirror spawn unmirrored local poison clouds that kill other mirrors or emit bogus ACT_KILL packets.
    if (in_cell() && is_guest() && !g_solo && maker && g_host_of.count(F<uint32_t>(maker, 0)))
        return;
    if (g_test_no_own_cloud && in_cell() && maker && maker == avatar() && !modes::cell_is_puppet(maker)) {
        // (puppet_poison lends a partner's puppet the avatar index for its step: that cloud is the partner's)
        g_n.own_clouds_held++;
        return;
    }
    if (in_cell() && maker && ((g_downed && our_avatar_cloud(maker)) || ko_puppet(maker))) {
        // BUG-0799: a knocked-out cell makes no cloud: our own, and a knocked-out partner's puppet (puppet_poison, and
        // the game's own poison step, which also runs for a puppet drawn here with a poison part: lab 20261112-063438)
        g_n.ko_clouds_blocked++;
        return;
    }
    uint32_t live0 = G() ? F<uint32_t>(G(), 0x1C + 0xC) : 0;
    // BUG-0958 / BUG-1649: the cells this cloud of a partner's puppet adds are that partner's (host or guest in g_solo)
    bool partner = g_fix_partner_poison && (is_host() || (is_guest() && g_solo)) && in_cell() && maker &&
                   modes::cell_is_puppet(maker);
    std::unordered_set<uint32_t> before;
    if (partner)
        for_each_cell([&](uint8_t*, uint32_t idx) { before.insert(idx); });
    o_Cloud(maker, size, at);
    if (partner) {
        if (g_partner_clouds.size() > 1024) // (stale entries: their slots hold other cells now)
            for (auto it = g_partner_clouds.begin(); it != g_partner_clouds.end();) {
                uint8_t* c = modes::cell_at(it->first);
                it = c && F<uint8_t>(c, 0x110) ? std::next(it) : g_partner_clouds.erase(it);
            }
        uint8_t owner = 255; // BUG-1513 / BUG-1649: whose puppet made it
        if (C.puppet_owner) {
            int po = C.puppet_owner(maker);
            if (po >= 0 && po < 8)
                owner = (uint8_t)po;
        }
        if (owner == 255) {
            for (int id = 0; id < 8; id++)
                if (puppet_cell(id) == maker) {
                    owner = (uint8_t)id;
                    break;
                }
        }
        if (owner != 255) {
            for_each_cell([&](uint8_t* c, uint32_t idx) {
                if (!before.count(idx) && c != maker)
                    g_partner_clouds[idx] = owner;
            });
        }
    }
    if (in_cell() && maker && modes::cell_is_puppet(maker)) {
        g_n.puppet_clouds++; // host (BUG-0716): a partner's cloud (puppet_poison, or the game's own poison step)
        if (g_downed)
            g_partner_clouds_while_down++; // BUG-1508
    }
    if (in_cell() && our_avatar_cloud(maker)) {
        g_n.clouds_made++;
        g_n.cloud_last = (G() ? F<uint32_t>(G(), 0x1C + 0xC) : 0) - live0; // cells added by it
    }
}

// BUG-0715 (class BUG-0428): the electric attack 0xE71520 (cdecl void(cell* attacker, int, u32* first target),
// from 0xE71980, the avatar's and every NPC's electric part, docs/re/cell.md#cell-electric-attack) chains to up
// to 32 cells near the attacker's electric parts and writes each one's hp itself (`hp -= GetDamageAmount`,
// no DamageCell, no message), then event 2 runs KillIfDead. On a guest the targets are mirrors: their hp came
// back with the host's next state and the host's creatures were never hurt by a guest's electric part (nor
// killed: the local KillIfDead was the mirror's). Now on a guest an attack of our avatar keeps the mirrors' hp
// (no local death) and sends each mirror's loss to the host (MSG_CELL_HIT, type 1: DamageCell plays the same
// animation 0xE); the host applies it through the game (BUG-0714, BUG-0715).
Zap_t o_Zap;
uintptr_t a_Zap;
// BUG-1243 (tests): zaps the game ran for a partner's puppet here (none seen: the electric step does not run for a
// puppet cell, lab 20261118-102744; docs/re/cell.md#cell-partner-attack-anim)
void SK_CDECL h_Zap(uint8_t* att, uint32_t a2, uint32_t* first)
{
    // VA-P1-08: Guest mirrors must not run local electric chain zaps against other mirrors.
    if (in_cell() && is_guest() && !g_solo && att && g_host_of.count(F<uint32_t>(att, 0)))
        return;
    if (in_cell() && att && modes::cell_is_puppet(att))
        g_n.puppet_zaps++;
    if (in_cell() && att && att == avatar())
        g_n.zaps++; // our avatar's electric attacks, with the fix or without
    if (in_cell() && g_downed && att && att == avatar()) {
        g_n.ko_bites_blocked++; // BUG-0509: a knocked-out cell zaps nobody
        return;
    }
    bool track_mirrors = in_cell() && is_guest() && att && att == avatar();
    bool track_puppets = can_pvp_any() && in_cell() && att && att == avatar() && C.puppets;
    uint8_t* av_before = (in_cell() && att && att != avatar()) ? avatar() : nullptr;
    int av_hp_before = av_before ? F<int>(av_before, kHp) : 0;
    if (!track_mirrors && !track_puppets) {
        // BUG-2254 / BUG-2253: enforce kInvuln / g_invuln_until and mating lock on avatar against NPC electric zaps
        const bool shield_av = av_before && ((g_fix_spawn_invuln && avatar_invulnerable(av_before)) ||
                                             avatar_mating_locked(av_before));
        uint8_t saved_inv = 0;
        bool swapped_inv = false;
        size_t inv_mark = 0;
        if (shield_av && skg::readable(av_before, kInvuln + 1)) {
            saved_inv = F<uint8_t>(av_before, kInvuln);
            if (!saved_inv) {
                if (game::lend_ledger_on()) {
                    inv_mark = game::swap_open(game::swap_undo_u8, av_before + kInvuln, saved_inv,
                                               "cell zap avatar spawn invuln");
                    swapped_inv = true;
                }
                F<uint8_t>(av_before, kInvuln) = 1;
            }
        }
        o_Zap(att, a2, first);
        if (shield_av && avatar() == av_before) {
            if (!saved_inv && skg::readable(av_before, kInvuln + 1))
                F<uint8_t>(av_before, kInvuln) = saved_inv;
            if (swapped_inv)
                game::swap_close(inv_mark);
            if (F<int>(av_before, kHp) < av_hp_before) {
                F<int>(av_before, kHp) = av_hp_before;
                F<uint8_t>(av_before, kDead) = 0;
                F<uint8_t>(av_before, kDying) = 0;
            }
            return;
        }
        if (swapped_inv)
            game::swap_close(inv_mark);
        if (av_before && avatar() == av_before && F<int>(av_before, kHp) < av_hp_before)
            note_avatar_hurt(); // BUG-1807 (GD-25): NPC electric attack resets proximity regen combat timer
        return;
    }
    // the mirrors near us and their hp before the attack (it reaches up to 32 cells in a chain)
    std::vector<std::pair<uint8_t*, int>> around;
    net::Vec3 me = pos_of(att);
    if (track_mirrors) {
        for (auto& [local, hidx] : g_host_of) {
            uint8_t* c = modes::cell_at(local);
            if (c && net::dist(pos_of(c), me) < 60.f)
                around.push_back({c, F<int>(c, kHp)});
        }
    }
    struct PuppetZap {
        int id;
        uint8_t* c;
        int hp;
        uint8_t invuln;
    };
    std::vector<PuppetZap> puppets;
    const bool use_ledger = game::lend_ledger_on();
    size_t zap_mark = 0;
    size_t zap_own = 0;
    if (track_puppets) {
        for (auto& p : C.puppets()) {
            uint8_t* pc = (uint8_t*)p.cell;
            if (!pc || !is_pvp_puppet_damageable(pc) || rivals_wscale_puppet_unsafe(pc) ||
                net::dist(pos_of(pc), me) >= 60.f) // BUG-1706 (CELL-08)
                continue;
            int saved_hp = F<int>(pc, kHp);
            uint8_t saved_invuln = F<uint8_t>(pc, kInvuln);
            puppets.push_back({p.id, pc, saved_hp, saved_invuln});
            if (use_ledger) {
                size_t m = game::swap_open(game::swap_undo_u8, pc + kInvuln, saved_invuln, "cell zap puppet invuln");
                if (zap_own == 0)
                    zap_mark = m;
                game::swap_open(game::swap_undo_u32, pc + kHp, (uintptr_t)(uint32_t)saved_hp, "cell zap puppet hp");
                game::swap_open(game::swap_undo_u8, pc + kDead, 0u, "cell zap puppet dead");
                game::swap_open(game::swap_undo_u8, pc + kDying, 0u, "cell zap puppet dying");
                zap_own += 4;
            }
            F<uint8_t>(pc, kInvuln) = 0;
        }
    }
    if (track_puppets) {
        callguard::Depth ff_scope(cell_ff_damageable_depth);
        o_Zap(att, a2, first);
    } else {
        o_Zap(att, a2, first);
    }
    if (av_before && avatar() == av_before && F<int>(av_before, kHp) < av_hp_before)
        note_avatar_hurt(); // BUG-1807 (GD-25)
    for (auto& [c, hp] : around) {
        int lost = hp - F<int>(c, kHp);
        if (lost <= 0)
            continue;
        F<int>(c, kHp) = hp; // the host decides (its state brings the result)
        auto it = g_host_of.find(F<uint32_t>(c, 0));
        if (it != g_host_of.end()) {
            send_hit(it->second, lost, 1);
            g_n.zap_hits++;
        }
    }
    for (auto& pz : puppets) {
        int lost = pz.hp - F<int>(pz.c, kHp);
        F<int>(pz.c, kHp) = pz.hp;
        F<uint8_t>(pz.c, kInvuln) = pz.invuln;
        F<uint8_t>(pz.c, kDead) = 0;
        F<uint8_t>(pz.c, kDying) = 0;
        if (lost > 0)
            send_pvp_hit(pz.id, lost, 1);
    }
    if (use_ledger && zap_own > 0)
        game::swap_close(zap_mark, zap_own);
}

// BUG-0350: the guest's bite on a mirror skips the game's DamageCell (the host applies it), and with
// it the health ring DamageCell shows when the avatar bites (ShowHealthRollover 0xE62340, before the
// hp change, docs/re/cell.md#cell-guest-bite-ring): the guest never saw the hp of what it bit. The
// ring is shown here under DamageCell's own conditions (damage > 0, the victim damageable and not
// spared); the hp change and the hurt reaction stay the host's (they come with the state).
// tests: whether a cell is inside the window (world_to_screen)
int on_screen_dbg(uint8_t* c)
{
    int sw = 0, sh = 0;
    H->screen_size(&sw, &sh);
    float w[3] = {F<float>(c, kPos), F<float>(c, kPos + 4), F<float>(c, kPos + 8)}, sc[2];
    return H->world_to_screen(w, sc) && sc[0] >= 0 && sc[1] >= 0 && sc[0] < sw && sc[1] < sh;
}

// tests: the game's health ring of cell <idx>: the timer of its entry in the cell UI's rollover pool
// (*cCellUI::_ptr + 0x9C, entries: +4 the cell's pool index, +0x24 a timer the game sets to 0.5),
// -1 when the cell has none (docs/re/cell.md#cell-guest-bite-ring)
float rollover_of(uint32_t idx)
{
    uint8_t* ui = a_CellUI ? *(uint8_t**)a_CellUI : nullptr;
    if (!ui || !idx)
        return -1.f;
    uint8_t* pool = ui + 0x9C;
    uint8_t* data = F<uint8_t*>(pool, 0);
    uint32_t high = F<uint32_t>(pool, 0x10), size = F<uint32_t>(pool, 0x14);
    if (!data || size < 0x28 || high > 4096)
        return -1.f;
    for (uint32_t i = 0; i < high; i++) {
        uint8_t* e = data + (size_t)i * size;
        if ((F<uint32_t>(e, 0) & 0xFFFF) == i && F<uint32_t>(e, 4) == idx)
            return F<float>(e, 0x24);
    }
    return -1.f;
}

const char* g_bite_ring_skip = "-"; // tests: why the last guest bite showed no ring
static void bite_ring(uint8_t* victim, uint8_t* attacker, int dmg)
{
    const char* why = !a_Rollover ? "nosym" : !cell_singletons_ready() ? "nosingleton" : dmg <= 0 ? "dmg"
                      : !F<uint32_t>(victim, 0x248) ? "gfx" : F<int>(victim, kHp) <= 0 ? "hp"
                      : F<uint8_t>(victim, kDead) || F<uint8_t>(victim, kDying) ? "dead"
                      : F<uint8_t>(victim, 0x17C) ? "lock" : F<uint8_t>(victim, kInvuln) ? "invuln"
                      : o_NoAttack_ptr() && o_NoAttack_ptr()(victim, attacker) ? "spared" : nullptr;
    g_bite_ring_skip = why ? why : "-";
    if (why)
        return;
    skg::cdecl_call<void>(a_Rollover, victim, F<int>(victim, kHp));
    g_n.bite_rings++;
}

static float g_cell_npc_dmg_carry = 0.0f; // BUG-2076: fractional carry for NPC bites on local avatar
LIFECYCLE_STATE(
    "cell.party_dmg_carry", lifecycle::kSession | lifecycle::kWorld, nullptr,
    [] { g_cell_npc_dmg_carry = 0.0f; },
    []() -> size_t { return g_cell_npc_dmg_carry > 0.0f ? 1u : 0u; });

// BUG-2076 / BUG-2200: Apply extra NPC-on-player Cell damage from all.party_difficulty using fractional accumulation.
static void apply_cell_party_extra_damage(uint8_t* victim, uint8_t* attacker, int lost, int type, float dt,
                                          bool is_player_damage)
{
    if (lost <= 0 || is_player_damage || g_downed || rivals_active() || !victim || victim != avatar() || !attacker ||
        attacker == victim)
        return;
    const bool attacker_is_puppet = C.puppet_owner && C.puppet_owner(attacker) >= 0;
    int extra = cell_logic::cell_party_extra_damage(lost, is_player_damage, g_downed, false, true, true,
                                                    attacker_is_puppet, party::percent_now(), g_cell_npc_dmg_carry);
    if (extra <= 0 || F<uint8_t>(victim, kDying) || F<uint8_t>(victim, kDead))
        return;
    int cur = F<int>(victim, kHp);
    if (cur <= 0)
        return;
    if (cur > extra) {
        F<int>(victim, kHp) = cur - extra;
        g_n.damage_taken += extra;
    } else {
        g_n.damage_taken += cur;
        F<int>(victim, kHp) = 0;
        h_KillCell(victim, F<uint32_t>(attacker, 0), F<void*>(victim, kRes), false, type, dt);
    }
}

static thread_local struct {
    bool active = false;
    uint8_t* att = nullptr;
    uint8_t* vic = nullptr;
    int dmg = 0;
} t_modsdk_cell_dmg;

bool SK_CDECL h_DamageCell(uint8_t* victim, uint8_t* attacker, const float* dir, int type, int x, float dt)
{
    if (!in_cell())
        return o_DamageCell(victim, attacker, dir, type, x, dt);
    struct ScopedCellDmgOverride {
        bool prev_active = false;
        uint8_t* prev_att = nullptr;
        uint8_t* prev_vic = nullptr;
        int prev_dmg = 0;
        bool armed = false;
        void arm(uint8_t* a, uint8_t* v, int d)
        {
            prev_active = t_modsdk_cell_dmg.active;
            prev_att = t_modsdk_cell_dmg.att;
            prev_vic = t_modsdk_cell_dmg.vic;
            prev_dmg = t_modsdk_cell_dmg.dmg;
            t_modsdk_cell_dmg.active = true;
            t_modsdk_cell_dmg.att = a;
            t_modsdk_cell_dmg.vic = v;
            t_modsdk_cell_dmg.dmg = d;
            armed = true;
        }
        ~ScopedCellDmgOverride()
        {
            if (armed) {
                t_modsdk_cell_dmg.active = prev_active;
                t_modsdk_cell_dmg.att = prev_att;
                t_modsdk_cell_dmg.vic = prev_vic;
                t_modsdk_cell_dmg.dmg = prev_dmg;
            }
        }
    } modsdk_dmg_override;
    if (modsdk_hooks::has_hooks(SC_HOOK_CELL_DAMAGE)) {
        ScEvCellDamage ev{};
        ev.struct_size = static_cast<uint32_t>(sizeof(ev));
        ev.attacker_cell_idx = (attacker && skg::readable(attacker, 4)) ? F<uint32_t>(attacker, 0) : 0u;
        ev.victim_cell_idx = (victim && skg::readable(victim, 4)) ? F<uint32_t>(victim, 0) : 0u;
        ev.damage_type = (type >= 0) ? static_cast<uint32_t>(type) : 4u;
        ev.damage = (attacker && victim && a_GetDamage)
                        ? static_cast<float>(skg::cdecl_call<int>(a_GetDamage, attacker, victim))
                        : 1.f;
        ev.is_host = is_host() ? 1u : 0u;
        const ScHookResult rc = modsdk_hooks::dispatch(SC_HOOK_CELL_DAMAGE, &ev);
        if (rc == SC_HOOK_BLOCK)
            return false;
        if (rc == SC_HOOK_MODIFIED && std::isfinite(ev.damage) && attacker && victim)
            modsdk_dmg_override.arm(attacker, victim, std::max(0, static_cast<int>(std::lround(ev.damage))));
    }
    if (g_downed && attacker && attacker == avatar() && victim != attacker) {
        g_n.ko_bites_blocked++; // BUG-0509: a knocked-out cell's spike, poison or bite hurts nobody
        return false;
    }
    // Damage to a player's cell is decided on that player's machine: there the host's NPC is a
    // mirror that swims into the real cell, and the guest's own collision step bites it (hurt_local,
    // then its DamageCell / KillCell hooks: knockout, revive). The host's picture of the guest
    // (a puppet, no collision pairs, invulnerable) takes nothing, or the guest would be bitten twice
    // (docs/re/cell.md 9). The guest tells the host which NPC bit it (MSG_CELL_BITTEN) for the
    // NPC's own after-bite behaviour.
    if (victim && C.puppet_owner) {
        int vo = C.puppet_owner(victim);
        if (vo >= 0) {
            if (attacker && attacker == avatar()) {
                if (can_pvp_hurt(vo)) {
                    int dmg = a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, attacker, victim) : 1;
                    send_pvp_hit(vo, dmg, type);
                    return false;
                }
                if (rivals_active())
                    rivals_hint_declare_war(vo);
            }
            if (is_host() && vo > 0)
                g_n.puppet_hits_dropped++;
            return false;
        }
    }
    if (victim && victim == avatar() && attacker && C.puppet_owner && C.puppet_owner(attacker) >= 0)
        return false; // BUG-0899: the partner's machine is authoritative for its attacks on our cell
    if (mate_copy_refuse(victim)) // BUG-1432: a partner's mate is its owner's game's
        return false;
    if (victim && victim == avatar() &&
        ((g_fix_spawn_invuln && avatar_invulnerable(victim)) || avatar_mating_locked(victim)))
        return false; // BUG-2253 / BUG-2254: protect avatar during spawn invuln and mating / egg-laying locks
    cell_logic::PoisonCloudHit poison_hit;
    if (victim && victim == avatar() && attacker && attacker != victim) {
        // BUG-0958: a partner's poison cloud (a mirror of the host's that is a player's product, or on the host a
        // cloud of a partner's puppet) never hurts our cell while players do not hurt each other
        auto am = is_guest() ? g_host_of.find(F<uint32_t>(attacker, 0)) : g_host_of.end();
        auto mm = am != g_host_of.end() ? g_mirrors.find(am->second) : g_mirrors.end();
        bool mirror_product = mm != g_mirrors.end() && mm->second.product;
        bool mirror_own = mm != g_mirrors.end() && mm->second.own_product; // BUG-1513
        bool partner_cloud = (is_host() || (is_guest() && g_solo)) && g_partner_clouds.count(F<uint32_t>(attacker, 0)) &&
                             F<uint8_t>(attacker, 0x110);
        const char* k = kind_of(attacker);
        g_own_hits_n++;
        snprintf(g_own_hit_last, sizeof g_own_hit_last, "%s_c%u_type=%d_%s%s_hp=%d", k, F<uint32_t>(attacker, 0), type,
                 am != g_host_of.end() ? "mirror" : modes::cell_is_puppet(attacker) ? "puppet" : "local",
                 mirror_product || partner_cloud ? " partner_product" : F<uint8_t>(attacker, 0x110) ? " own_product" : "",
                 F<int>(victim, kHp));
        if (mirror_own && !strcmp(k, "poison") && g_fix_own_cloud) {
            g_own_cloud_refused++; // BUG-1513: our own cloud (the host's mirror of it) never hurts our cell
            return false;
        }
        if ((mirror_product || partner_cloud) && !strcmp(k, "poison")) {
            // BUG-1552 / BUG-2200: attribute poison cloud to its owning player (0..3) so 3-4p Cell Rivals gates
            // damage strictly on War and routes lethal poison kills through kSubPvpKill, while Together classifies
            // allowed player-owned clouds as player damage before party difficulty scaling.
            uint8_t my_id = (C.sess && C.sess->connected()) ? C.sess->my_id() : 0;
            bool has_owner = false;
            uint8_t cloud_owner = 255;
            if ((is_host() || (is_guest() && g_solo)) && partner_cloud) {
                auto pc_it = g_partner_clouds.find(F<uint32_t>(attacker, 0));
                if (pc_it != g_partner_clouds.end()) {
                    has_owner = true;
                    cloud_owner = pc_it->second;
                }
            } else if (is_guest() && am != g_host_of.end()) {
                has_owner = mirror_cloud_owner(am->second, &cloud_owner);
            }
            bool valid_owner = has_owner && rivals::valid_player(cloud_owner);
            bool war_with_owner = valid_owner && rivals::at_war(my_id, cloud_owner);
            bool together_allow = !g_fix_partner_poison || players_hurt_each_other();
            bool allow_poison = cell_rivals_logic::allow_poison_cloud_pvp(
                rivals_active(), my_id, has_owner, cloud_owner, war_with_owner, can_pvp_any(), together_allow);
            // BUG-1807 (GD-05): block lingering rival poison clouds across diverged growth tiers
            bool scale_diverged = allow_poison && rivals_active() && valid_owner && cloud_owner != my_id &&
                                  rivals_peer_scale_diverged(cloud_owner);
            poison_hit = cell_logic::classify_poison_cloud_hit(
                true, rivals_active(), my_id, has_owner, cloud_owner, valid_owner, allow_poison, scale_diverged,
                g_fix_own_cloud);
            if (!poison_hit.allow) {
                if (poison_hit.refuse_as_own)
                    g_own_cloud_refused++;
                else
                    g_n.partner_poison_refused++;
                return false;
            }
            g_n.partner_poison_taken++;
            if (poison_hit.note_ff_revive_block && avatar_can_take_hit(victim))
                note_ff_attacker(poison_hit.ff_attacker); // BUG-1685: poison FF attacker cannot auto-revive victim
        }
    }
    if (is_guest() && victim) {
        auto it = g_host_of.find(F<uint32_t>(victim, 0));
        if (it != g_host_of.end()) { // a mirror: the host applies the bite
            if (attacker == avatar()) {
                int dmg = a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, attacker, victim) : 1;
                send_hit(it->second, dmg, type);
                bite_ring(victim, attacker, dmg);
            } else // tests: the other attackers of a mirror (another mirror, a puppet: their hits are the host's / their owner's)
                note_foreign_hit(attacker);
            return false;
        }
        if (victim == avatar() && attacker && g_host_of.count(F<uint32_t>(attacker, 0)))
            g_n.hurt_local++; // a mirror bit us here: the only way a host NPC hurts us (see above)
    }
    if (victim && victim == avatar()) { // damage our own cell takes (diagnostics: is the guest as exposed?)
        int before = F<int>(victim, kHp);
        bool was_alive = !F<uint8_t>(victim, kDying) && !F<uint8_t>(victim, kDead) && before > 0;
        net::Vec3 death_pos = pos_of(victim);
        float death_scale = world_scale();
        int death_lvl = F<int>(victim, kLevel);
        bool r = o_DamageCell(victim, attacker, dir, type, x, dt);
        int lost = before - F<int>(victim, kHp);
        if (lost > 0)
            note_avatar_hurt(); // BUG-1807 (GD-25): reset proximity regen combat timer
        if (lost > 0 && !g_downed) {
            g_n.bites_taken++;
            g_n.damage_taken += lost;
            apply_cell_party_extra_damage(victim, attacker, lost, type, dt, poison_hit.player_owned_poison);
        }
        if (poison_hit.rivals_pvp_kill && was_alive &&
            (F<int>(victim, kHp) <= 0 || F<uint8_t>(victim, kDying) || F<uint8_t>(victim, kDead))) {
            // BUG-1552 & Pass 2C P2 #4: lethal war poison cloud kill drops 3 physical meat chunks and records kill
            // with explicit poison cause so Host accepts Guest-vs-Guest poison kills even in Editor / scale-solo.
            rivals_report_pvp_kill(poison_hit.rivals_killer, death_pos, death_scale, death_lvl,
                                   cell_rivals_logic::kPvpKillCausePoison);
        }
        if (lost > 0 && is_guest() && attacker) {
            // a mirror bit us: on the host that NPC only touched our puppet (no bite there), so it
            // would chase us on and on. The host runs its after-bite rest (0xE57930 -> 0xE578B0).
            auto it = g_host_of.find(F<uint32_t>(attacker, 0));
            if (it != g_host_of.end()) {
                net::Writer w;
                wire::cell::Bitten{it->second}.write(w);
                C.sess->send_reliable_to(0, net::MSG_CELL_BITTEN, w);
                g_n.bitten_sent++;
            }
        }
        return r;
    }
    if (victim && attacker && attacker == avatar()) { // our own bites on the host's cells (diagnostics)
        int before = F<int>(victim, kHp);
        bool r = o_DamageCell(victim, attacker, dir, type, x, dt);
        g_n.own_bites++;
        if (F<int>(victim, kHp) < before || F<uint8_t>(victim, kDying))
            g_n.own_hits++;
        return r;
    }
    return o_DamageCell(victim, attacker, dir, type, x, dt);
}

// A carnivore's mouth does not bite through DamageCell: the event dispatcher 0xE7E130 runs
// EatChunkA 0xE7DD90 (event 0x13) / EatChunkB 0xE7DBD0 (0x14), cdecl void(u32 eaterIdx,
// u32 victimIdx, u32 ev+0x30, u32 ev+0x3C, float dt): the eater gets the food (OnEat), the victim
// loses GetDamageAmount(eater, victim) hp and KillIfDead may kill it (docs/re/cell.md 10). On the
// guest the victim is a mirror: its hp came back with the next state of the host, the host never
// heard of the bite (the guest could not hurt the host's creatures with a mouth), and a lethal
// chunk killed the mirror only here. The guest now sends the bite to the host as MSG_CELL_HIT
// (type 6, as the host's own chunk bites) and keeps the mirror alive until the host decides.
Chunk_t o_ChunkA, o_ChunkB;

static void chunk(Chunk_t orig, uint32_t eater, uint32_t victim, uint32_t a, uint32_t b, float dt)
{
    uint8_t* e = in_cell() ? modes::cell_at(eater) : nullptr;
    uint8_t* v = e ? modes::cell_at(victim) : nullptr;
    if (!v) {
        orig(eater, victim, a, b, dt);
        return;
    }
    if (g_downed && e == avatar()) { // BUG-0364: a knocked-out mouth does not bite
        g_n.ko_eats_blocked++;
        detach_pair_attachments(e, v);
        return;
    }
    if (mate_copy_refuse(v)) { // BUG-1432: no chunk off a partner's mate (it fed the eater)
        detach_pair_attachments(e, v);
        return;
    }
    if (v == avatar() &&
        ((g_fix_spawn_invuln && avatar_invulnerable(v)) || avatar_mating_locked(v))) { // BUG-2253 / BUG-2254
        detach_pair_attachments(e, v);
        return;
    }
    if (C.puppet_owner) {
        int vo = C.puppet_owner(v);
        if (vo >= 0) {
            if (e == avatar()) {
                if (can_pvp_hurt(vo)) {
                    int dmg = a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, e, v) : 1;
                    send_pvp_hit(vo, dmg, 6);
                } else if (rivals_active()) {
                    rivals_hint_declare_war(vo);
                }
            }
            detach_pair_attachments(e, v);
            return; // BUG-0899: never mutate a puppet locally
        }
        if (v == avatar() && C.puppet_owner(e) >= 0) {
            detach_pair_attachments(e, v);
            return; // partner's machine sends the hit
        }
    }
    if (e == avatar() && !is_guest())
        g_n.own_chunks++;
    auto it = is_guest() ? g_host_of.find(victim) : g_host_of.end();
    if (g_mirror_fixes && it != g_host_of.end() && e == avatar()) {
        double now = H ? H->time_seconds() : 0.0;
        // BUG-1686: prevent infinite chunk-eating on a mirrored cell while waiting for host removal
        if (F<uint8_t>(v, kDead) || F<uint8_t>(v, kDying) ||
            (g_fix_eat_once && (g_eaten.has(it->second, now) || g_chunk_killed.has(it->second, now)))) {
            detach_pair_attachments(e, v);
            return;
        }
        if (!g_chunk_cd.first(it->second, now, g_fix_eat_once)) {
            detach_pair_attachments(e, v);
            return;
        }
        int dmg = a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, e, v) : 1;
        send_hit(it->second, dmg, 6);
        g_n.chunks_sent++;
        // the bite shows here (food, health ring, push), but the mirror does not die here
        int hp = F<int>(v, kHp);
        if (hp - dmg <= 0) {
            g_chunk_killed.first(it->second, now, g_fix_eat_once);
            F<int>(v, kHp) = dmg + 1;
        }
        orig(eater, victim, a, b, dt);
        F<int>(v, kHp) = std::max(1, hp - dmg);
        return;
    }
    int before = victim == avatar_idx() ? F<int>(v, kHp) : 0;
    orig(eater, victim, a, b, dt);
    if (victim == avatar_idx() && F<int>(v, kHp) < before) {
        note_avatar_hurt(); // BUG-1807 (GD-25): reset proximity regen combat timer
        if (!g_downed) {
            int lost = before - F<int>(v, kHp);
            g_n.bites_taken++;
            g_n.damage_taken += lost;
            apply_cell_party_extra_damage(v, e, lost, 6, dt, false);
            if (is_guest()) { // a mirror bit a chunk off us: the host's NPC rests after it (as for a bite)
                auto at = g_host_of.find(eater);
                if (at != g_host_of.end()) {
                    g_n.chunks_taken++;
                    net::Writer w;
                    wire::cell::Bitten{at->second}.write(w);
                    C.sess->send_reliable_to(0, net::MSG_CELL_BITTEN, w);
                    g_n.bitten_sent++;
                }
            }
        }
    }
}
void SK_CDECL h_ChunkA(uint32_t e, uint32_t v, uint32_t a, uint32_t b, float dt) { chunk(o_ChunkA, e, v, a, b, dt); }
void SK_CDECL h_ChunkB(uint32_t e, uint32_t v, uint32_t a, uint32_t b, float dt) { chunk(o_ChunkB, e, v, a, b, dt); }

void guest_kill_later(uint32_t idx, uint32_t killer, bool use_res, int type, float dt);
KillCell_t o_KillCell;
std::unordered_map<uintptr_t, uint32_t> g_destroy_callers; // diagnostics: who destroyed a mirror
bool SK_CDECL h_KillCell(uint8_t* c, uint32_t killer, void* res, bool by_player, int type, float dt)
{
    if (uint32_t hidx = !g_replay && g_mirror_fixes && in_cell() ? mirror_key(c) : 0) {
        // Our avatar killed a cell of the host's pool (a lethal bite, the chunks a mouth tears off
        // 0xE7DD90 / 0xE7DBD0 -> KillIfDead, ...). Killed here, its death and its meat (KillCell's loot)
        // stayed on this machine: the loot was purged as cells the host does not have, the host's
        // creature lived on. The host kills it; its death and loot come back with the state.
        g_n.mirror_kills++;
        g_destroy_callers[((uintptr_t)__builtin_return_address(0) - H->rebase(0)) | 0x20000000u]++;
        // VA-P1-08: only relay ACT_KILL when our own avatar/player caused the mirror's death.
        if (cell_logic::should_send_mirror_kill(by_player, killer, avatar_idx(), F<uint8_t>(c, kDying) != 0,
                                                F<uint8_t>(c, kDead) != 0)) {
            if (kill_send_first(hidx, H->time_seconds())) {
                send_act(hidx, ACT_KILL, (uint8_t)type, 0, false);
                g_n.kills_sent++;
            } else
                g_n.kills_dup_sent++; // BUG-0632: killed already, the host decides
        }
        return false;
    }
    if (mate_copy_refuse(c)) // BUG-1432: a partner's mate does not die here (its loot was free meat)
        return false;
    if (in_cell() && c && modes::cell_is_puppet(c))
        return false; // BUG-0899: a partner's puppet never dies locally
    if (in_cell() && go_down(c))
        return false;
    if (g_in_guest_attack) // BUG-0714: a guest's attack replayed through the game is a player's kill
        by_player = true;
    bool npc = in_cell() && c && c != avatar() && !modes::cell_is_puppet(c) && !F<uint8_t>(c, kDying) && !F<uint8_t>(c, kDead);
    if (npc && g_in_guest_attack && game::inside_frame()) {
        // DamageCell can call us directly on a lethal replayed hit (EP1 0xE7A8D8).
        guest_kill_later(F<uint32_t>(c, 0), killer, res != nullptr, type, dt);
        return true;
    }
    bool allow_local = is_guest() && !g_solo && in_cell() && c && c != avatar() && !modes::cell_is_puppet(c) &&
                       !g_host_of.count(F<uint32_t>(c, 0)) &&
                       (is_recent_goldie(c, F<uint32_t>(c, 0)) || rivals_active());
    bool r = false;
    if (allow_local) {
        callguard::Depth ld(g_local_loot_depth);
        r = o_KillCell(c, killer, res, by_player, type, dt);
    } else {
        r = o_KillCell(c, killer, res, by_player, type, dt);
    }
    if (npc && F<uint8_t>(c, kDying))
        g_n.npc_deaths++;
    return r;
}

Break_t o_Break;
void SK_CDECL h_Break(uint8_t* victim, uint8_t* attacker, float f)
{
    if (g_downed && in_cell() && attacker && attacker == avatar() && victim != attacker) {
        g_n.ko_bites_blocked++; // BUG-0509: nor kills
        return;
    }
    if (uint32_t hidx = g_mirror_fixes && in_cell() ? mirror_key(victim) : 0) {
        // Bite 0xE7B0A0 breaks the victim instead of damaging it when the bite is lethal: effect, then
        // (event 5 0xE7ADD0) its loot and DestroyCell(idx, 1). On a mirror all of it happened here only
        // (the meat stayed on the guest and was purged as stray, the host never saw the kill): the
        // host breaks its own cell (ACT_BREAK), with the same death and loot, mirrored back.
        g_n.mirror_kills++;
        g_destroy_callers[((uintptr_t)__builtin_return_address(0) - H->rebase(0)) | 0x10000000u]++;
        int st = F<int>(victim, 0x18C);
        bool lethal = attacker && attacker == avatar() && st != 7 && st != 8 && st != 9 && !F<uint8_t>(victim, kDead);
        if (lethal && !kill_send_first(hidx, H->time_seconds())) {
            g_n.kills_dup_sent++; // BUG-0632: we broke it already, the host's death comes with its state
        } else if (lethal) {
            effect(victim, "cell_death_break");
            send_act(hidx, ACT_BREAK, 0, 0, false);
            g_n.kills_sent++;
            g_n.breaks_sent++;
        }
        return;
    }
    if (mate_copy_refuse(victim)) // BUG-1432: the lethal bite's BreakOrSwallow (Bite asks no +0x111 there)
        return;
    if (in_cell() && victim && victim == avatar() &&
        ((g_fix_spawn_invuln && avatar_invulnerable(victim)) || avatar_mating_locked(victim)))
        return; // BUG-2253 / BUG-2254: protect avatar from lethal break during spawn invuln / mating cutscene
    if (in_cell() && victim && C.puppet_owner) {
        int vo = C.puppet_owner(victim);
        if (vo >= 0) {
            if (attacker && attacker == avatar()) {
                if (can_pvp_hurt(vo)) {
                    int dmg = a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, attacker, victim) : 2;
                    send_pvp_hit(vo, dmg, 4);
                } else if (rivals_active()) {
                    rivals_hint_declare_war(vo);
                }
            }
            return;
        }
        if (victim == avatar() && attacker && C.puppet_owner(attacker) >= 0)
            return;
    }
    if (in_cell() && go_down(victim))
        return;
    if (in_cell() && victim && victim != avatar() && !modes::cell_is_puppet(victim)) {
        g_n.npc_deaths++;
        if (is_guest() && !g_solo && !g_host_of.count(F<uint32_t>(victim, 0)) &&
            (is_recent_goldie(victim, F<uint32_t>(victim, 0)) || rivals_active()))
            note_guest_local_break(victim);
    }
    o_Break(victim, attacker, f);
}

// BUG-0635 (cell.levelup_keep retired in 0.8.15): RemoveCellsOfOldScale keeps cells inside any partner's visible box.
bool g_in_wipe; // inside RemoveCellsOfOldScale (Host and Guest)
CALL_GUARD("cellsync.in_wipe", g_in_wipe);
std::unordered_map<uint32_t, AreaMark> g_area_mark;
float g_centre_err_max, g_centre_err_moving; // tests (BUG-1064): the farthest a partner's view centre was from its cell (settled / scale moving)
AreaCull g_area_cull[4];
uint32_t g_sim_frame, g_boxes_frame, g_area_skips0; // h_WorldScale counts SimUpdates; pop_tiles notes its box build
void area_cull_note(uint8_t area, uint8_t* c);
uintptr_t a_CullRet; // DestroyCell's return address in the cell update after ShouldCullCell (0xE7C3E6)
// host: is the sphere (pos, radius) inside a partner's visible box (as 0xE5CDE0 tests the host's own box)?
bool pos_in_partner_view(const float pos[3], float radius)
{
    if (!pos || !std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(radius))
        return false;
    for (int id = 1; id < 4; id++) {
        uint8_t* pc = puppet_cell(id);
        if (!pc)
            continue;
        float dx = std::fabs(pos[0] - F<float>(pc, kPos));
        float dy = std::fabs(pos[1] - F<float>(pc, kPos + 4));
        if (dx <= 15.f + radius && dy <= 11.f + radius)
            return true;
    }
    return false;
}
bool in_partner_view(uint8_t* c)
{
    if (!c || !skg::readable(c, kSize + 4))
        return false;
    float r = 1.7f * F<float>(c, kSize);
    return pos_in_partner_view((const float*)(c + kPos), r);
}
Destroy_t o_Destroy;
std::map<uintptr_t, uint32_t> g_dbg_destroy_by; // RE (BUG-0355): DestroyCell calls by return address
// Guest: the cells our avatar touched lately (HandleCollisionPair with the avatar), local index -> time.
// Only these can have been eaten or swallowed by us.
std::unordered_map<uint32_t, double> g_touched;
// BUG-0827: SwallowWhole 0xE7D880 of a cell with a model (every creature) plays "cell_death_eaten" and destroys the
// cell only at the end of that animation (event 7), long after the touch that started it: h_Destroy took the
// destroy of a mirror our avatar swallowed for the game's own (not touched within 1 s), sent no ACT_GONE and the
// host's cell lived on (eaten again) while the meal still came. Now the swallow marks the mirror (local index ->
// time) and its destroy in the next 10 s counts as eaten (BUG-0827).
std::unordered_map<uint32_t, double> g_swallowed;
std::unordered_map<int, void*> g_puppet_seen;
std::unordered_map<uint32_t, SentCell> g_sent_at;
double g_sent_pruned;
// BUG-0480: host cells destroyed less than 2 s after their first send, by the caller of DestroyCell
std::map<uintptr_t, uint32_t> g_quick_destroy;

std::map<uintptr_t, uint32_t> g_product_destroys; // tests (BUG-0716): who destroys our poison clouds, by return address
uintptr_t a_PoisonCullRet; // the visibility step's DestroyCell of a poison cell outside the active area (0xE78C37)
uint32_t g_mate_gone_by;
double g_mate_gone_at = -1;
void SK_CDECL h_Destroy(uint32_t idx, bool loot, float f, int x)
{
    if (in_cell() && idx && idx == mate_idx() && modes::cell_at(idx)) { // tests (BUG-1186): who removes our mate
        g_mate_gone_by = (uint32_t)((uintptr_t)__builtin_return_address(0) - H->rebase(0));
        g_mate_gone_at = H->time_seconds();
    }
    if (in_cell() && is_guest()) {
        uint8_t* pc = modes::cell_at(idx);
        uintptr_t ra = (uintptr_t)__builtin_return_address(0);
        if (pc && pc != avatar() && F<uint8_t>(pc, 0x110) && !g_host_of.count(idx) && !modes::cell_is_puppet(pc)) {
            // tests (BUG-0716): a guest's game has no active tiles of its own, so the visibility step 0xE78C00
            // destroys every poison cloud of its avatar in the frame it is made ("outside the active area",
            // lab 20261108-042625: 101 of 101 at 0xE78C37); kept, they still met no mirror (lab 20261108-043126).
            // The host makes the guest's clouds instead (puppet_poison)
            g_n.products_kept += a_PoisonCullRet && ra == a_PoisonCullRet;
            if (g_product_destroys.size() < 32)
                g_product_destroys[ra - H->rebase(0)]++;
        }
    }
    if (is_host() && in_cell()) {
        auto st = g_sent_at.find(idx);
        if (st != g_sent_at.end() && H->time_seconds() - st->second.first < 2.0) {
            g_n.quick_destroys++;
            g_quick_destroy[(uintptr_t)__builtin_return_address(0) - H->rebase(0)]++;
        }
    }
    if (in_cell()) {
        // A partner's cell is ours to remove (modes::cell_despawn forgets it before it destroys it).
        // The game removed it on a level change (RemoveCellsOfOldScale), when an NPC broke or swallowed
        // it, ...: the partner blinked out and in again with an "appeared in the world" message each
        // time (13 times in 10 minutes). Its owner decides what happens to it.
        uint8_t* c = modes::cell_at(idx);
        if (c && modes::cell_is_puppet(c)) {
            uintptr_t ra = (uintptr_t)__builtin_return_address(0) - H->rebase(0);
            g_destroy_callers[ra | 0x80000000u]++;
            g_n.puppet_saves++;
            F<uint8_t>(c, kDead) = 0;
            F<uint8_t>(c, kDying) = 0;
            return;
        }
    }
    if (g_in_wipe && is_host()) { // BUG-0635: the host's level change and a partner's screen
        uint8_t* c = modes::cell_at(idx);
        if (c && c != avatar() && !modes::cell_is_puppet(c)) {
            if (in_partner_view(c)) {
                g_n.wipe_kept++;
                return;
            }
            g_n.wipe_destroyed++;
        }
    }
    if (is_guest() && !g_our_destroy && !modes::cell_in_our_destroy() && in_cell()) {
        auto it = g_host_of.find(idx);
        if (it != g_host_of.end()) {
            uintptr_t ra = (uintptr_t)__builtin_return_address(0);
            // Pass 3 (CC-05): reject SoftBodyLod culls (0x00E78C37/95/C6) and RemoveCellsOfOldScale wipes from
            // treating a recently touched mirrored cell as eaten (prevents deleting Host's shared part/poison).
            if (cell_logic::guest_destroy_is_non_eat_cull(g_in_wipe, ra, a_PoisonCullRet, a_SoftLod)) {
                g_destroy_callers[ra]++;
                g_n.kept++;
                return;
            }
            auto t = g_touched.find(idx);
            bool touched = t != g_touched.end() && H->time_seconds() - t->second <= 1.0;
            // BUG-0827: a mirror our avatar swallowed whole is destroyed at the end of its "eaten" animation (event 7)
            auto sw = g_swallowed.find(idx);
            bool swallowed = sw != g_swallowed.end() && H->time_seconds() - sw->second <= 10.0;
            if (sw != g_swallowed.end())
                g_swallowed.erase(sw);
            touched = touched || swallowed;
            g_destroy_callers[touched ? ((ra - H->rebase(0)) | 0x40000000u) : ra]++;
            if (!touched) {
                // Not our doing: the game removes it for its own reasons (a poison cloud outside our
                // active area 0xE78C00, the cells of the old scale on a level change 0xE7CD10, the area
                // cleared around a hatching cell 0xE78B20, size 0). It is the host's cell: the host
                // decides, the mirror stays until the host's state drops it. Reported, these made
                // the host destroy cells nobody had eaten (docs/stability/cell.md).
                g_n.kept++;
                return;
            }
            // we ate it (or swallowed it): the host removes it the same way (with its loot, if the
            // game asked for loot) and adds what we got for it, once (not if someone ate it first)
            send_act(it->second, ACT_GONE, loot ? 1 : 0, g_pend_food, g_pend_plant);
            if (++g_gone_sends[it->second] > 1)
                g_n.gone_again++; // BUG-0636: the same host cell eaten again (a mirror made again)
            if (g_gone_sends.size() > 512)
                g_gone_sends.clear();
            g_eaten.first(it->second, H->time_seconds(), g_fix_eat_once);
            g_pend_food = 0;
            g_n.eats_sent++;
            g_mirrors.erase(it->second);
            g_host_of.erase(it);
            if (t != g_touched.end())
                g_touched.erase(t);
            loot = false;
        }
    }
    // RE (BUG-0355): does the game's DestroyCell give the cell's soft-body particles back?
    uint8_t* dc = modes::cell_at(idx);
    uint8_t* dparts = G() ? F<uint8_t*>(G(), 0x4108) : nullptr;
    int dn = dc ? F<int>(dc, 0x250) : 0, before = dparts ? F<int>(dparts, 0x1BD54) : 0;
    bool dgfx = dc && F<uint32_t>(dc, 0x248);
    if (dc)
        g_dbg_destroy_by[(uintptr_t)__builtin_return_address(0)]++;
    if (!g_area_mark.empty()) {
        auto am = g_area_mark.find(idx);
        if (am != g_area_mark.end() && !am->second.by) {
            am->second.by = (uint32_t)((uintptr_t)__builtin_return_address(0) - H->rebase(0));
            if (dc && a_CullRet && (uintptr_t)__builtin_return_address(0) == a_CullRet)
                area_cull_note(am->second.area, dc);
        }
    }
    bool allow_local_loot = is_guest() && !g_solo && in_cell() && loot && dc && dc != avatar() &&
                            !modes::cell_is_puppet(dc) && !g_host_of.count(idx) &&
                            (is_recent_goldie(dc, idx) || rivals_active());
    if (allow_local_loot) {
        callguard::Depth ld(g_local_loot_depth);
        o_Destroy(idx, loot, f, x);
    } else {
        o_Destroy(idx, loot, f, x);
    }
    if (dc && dparts && dn > 1) {
        g_n.dbg_destroys++;
        g_n.dbg_expect += (uint32_t)dn;
        g_n.dbg_freed += (uint32_t)std::max(0, before - F<int>(dparts, 0x1BD54));
        g_n.dbg_nogfx += !dgfx;
        g_n.dbg_alive += modes::cell_at(idx) != nullptr;
    }
}

// BUG-0364: the knockout holds our cell in place at hp 1 (downed_tick), but the game's contact
// events still ran: food floating into it was eaten (event 0x12, EatFood 0xE7DF40 -> OnEat ->
// AvatarEat -> AddFoodPoints), so the cell came back from its respawn bigger than "small again".
// A knocked-out cell eats nothing: the food stays where it is for whoever comes.
// BUG-1514 (CELL-14 of the external audit of 0.7.15.5): EatFood shrinks the plant one level in place (TargetSize times
// TileSizes[L - 1] / TileSizes[L], +0x358 = L - 1, 0xE7DFDB) unless the level below is out of the view's range (then it
// destroys it, which a guest sends as ACT_GONE). A guest's bite on a plant mirror shrank only its own mirror and sent
// nothing but the points: the host's plant stayed whole (the partners ate the same food again) and the guest's mirror
// kept its lower level. On: the guest sends ACT_SHRINK with the new level (to a host of cell 1.2 or newer) and its
// points with it; the host shrinks its plant the game's way. Off (`coop.fix cell.plant_shrink off`): 0.7.16.1.
bool g_fix_plant_shrink = true;
COOP_FIX("cell.plant_shrink", "BUG-1514", g_fix_plant_shrink,
         "cell: a plant a guest bites shrinks in the host's game too (it stayed whole there: the same food eaten twice)");
unsigned g_shrinks_sent, g_shrinks_old_host, g_shrinks_applied, g_shrinks_refused; // tests (BUG-1514)
static bool host_reads_shrink()
{
    bool has = false;
    std::vector<net::FamilyRev> f;
    return C.sess && C.sess->host_families(has, f) &&
           net::compat::has_minor(f, has, (uint8_t)net::Family::cell, 1, kCellMinorShrink);
}
bool shrink_plant(uint8_t* c, int new_level)
{
    const float* sizes = a_TileSizes ? (const float*)a_TileSizes : nullptr;
    float k = 1.f;
    if (!c || !cell_logic::plant_shrink(F<int>(c, kLevel), new_level, sizes, k)) {
        g_shrinks_refused++;
        return false;
    }
    F<float>(c, kTargetSize) *= k;
    F<int>(c, kLevel) = new_level;
    if (F<float>(c, 0x1F0) > 0.f)
        F<float>(c, 0x1F0) = 0.f;
    g_shrinks_applied++;
    return true;
}
EatFood_t o_EatFood;
void SK_CDECL h_EatFood(uint32_t eater, uint32_t food, void* ref, float dt)
{
    if (g_downed && in_cell() && eater == avatar_idx() && avatar()) {
        g_n.ko_eats_blocked++;
        detach_pair_attachments(avatar(), modes::cell_at(food));
        return;
    }
    // BUG-1514: our bite on a plant mirror (a host's plant)
    uint32_t hidx = 0;
    int level = 0;
    if (g_fix_plant_shrink && is_guest() && in_cell() && eater == avatar_idx())
        if (auto it = g_host_of.find(food); it != g_host_of.end())
            if (uint8_t* c = modes::cell_at(food)) {
                hidx = it->second;
                level = F<int>(c, kLevel);
            }
    o_EatFood(eater, food, ref, dt);
    if (!hidx)
        return;
    uint8_t* c = modes::cell_at(food);
    auto it = g_host_of.find(food);
    if (!c || it == g_host_of.end() || it->second != hidx || F<int>(c, kLevel) != level - 1)
        return; // eaten whole (DestroyCell: ACT_GONE went), or not shrunk
    if (!host_reads_shrink()) {
        g_shrinks_old_host++; // (an older host would take the act for a kill: its plant stays whole, as before)
        return;
    }
    send_act(hidx, ACT_SHRINK, (uint8_t)(level - 1), g_pend_food, g_pend_plant);
    g_pend_food = 0;
    g_shrinks_sent++;
}

// BUG-0746: Simulator::Cell::ExecuteInteraction 0xE7E7F0, cdecl void(interaction*, float dt): +0 eater idx (A),
// +4 the other (B), +8 kind. Kinds 9 / 10 of our knocked-out avatar as the eater become kind 1 (contact push only).
ExecInter_t o_ExecInter;
uintptr_t a_ExecInter;
static cell_logic::Once g_interact_cd(0.35);

void SK_CDECL h_ExecInter(uint32_t* in, float dt)
{
    if (in && in_cell() && avatar() && in[0] == avatar_idx() &&
        cell_logic::ko_blocks_exec_inter(g_fix_ko_no_swallow, g_downed, in[2], true)) {
        // BUG-0746 / BUG-1685: a knocked-out cell cannot swallow, bite, spike, pierce, grab or collect tokens
        g_n.ko_swallows_blocked++;
        uint32_t k = in[2];
        in[2] = 1;
        o_ExecInter(in, dt);
        in[2] = k;
        return;
    }
    // BUG-1822 / BUG-1865: in Cell Rivals (on both Host and Guests), if our local avatar swims into a type-6 part
    // fragment for a part it already owns (on Host: while a connected Guest still lacks it; on Guest: whenever Guest
    // already owns it, since destroying a shared fragment yields zero benefit and denies it to peers), downgrade
    // kind 0x12 (CollectPart) to contact push (1) so the fragment stays intact for players who still need it.
    if (g_fix_rivals_peer_parts && rivals_active() && in && in_cell() && avatar() && in[0] == avatar_idx() &&
        in[2] == 0x12u) {
        int unlock_type = -1;
        uint8_t* tok = modes::cell_at(in[1]);
        if (tok && res_part_unlock(tok, &unlock_type) && unlock_type >= 0 && unlock_type < 13) {
            uint16_t peer_need = is_host() ? rivals_peer_needed_parts_mask() : 0u;
            uint16_t local_owned = is_guest() ? cell_rivals_logic::mask_from_states(part_states()) : 0u;
            if (cell_rivals_logic::should_preserve_part_fragment(g_fix_rivals_peer_parts, true, is_host(),
                                                                 unlock_type, peer_need, local_owned)) {
                rivals_note_peer_part_vacuum_blocked();
                uint32_t k = in[2];
                in[2] = 1;
                o_ExecInter(in, dt);
                in[2] = k;
                return;
            }
        }
    }
    // BUG-1656: relay guest ExecuteInteraction kinds 0x06 (spike bud), 0x14 (epic weak part), 0x15 (special grab)
    // when acting on a host mirror cell. For kind 0x06, downgrade locally to contact push (1) so the guest does not
    // spawn an orphan local bud outside g_host_of (the host spawns the real bud and mirrors it back).
    if (is_guest() && !g_solo && in && in_cell() && avatar() && !g_downed && in[0] == avatar_idx() &&
        (in[2] == 0x06u || in[2] == 0x14u || in[2] == 0x15u)) {
        auto it = g_host_of.find(in[1]);
        if (it != g_host_of.end()) {
            uint32_t key = (it->second << 5) ^ in[2];
            double now = H ? H->time_seconds() : 0.0;
            if (g_interact_cd.first(key, now, true)) {
                float hit_pos[3], normal[3];
                memcpy(hit_pos, in + 6, sizeof hit_pos);
                memcpy(normal, in + 9, sizeof normal);
                send_cell_interact((uint8_t)in[2], it->second, in[3], in[4], hit_pos, normal);
            }
            if (cell_logic::should_downgrade_guest_mirror_interact(in[2])) {
                if (in[2] == 0x06u) {
                    uint8_t* av = avatar();
                    if (av && cell_singletons_ready() && a_CellPlayAnim && F<uint32_t>(av, 0x248))
                        skg::cdecl_call<float>(a_CellPlayAnim, av, 0, 0x1C, F<int>(av, 0x1B0));
                }
                uint32_t k = in[2];
                in[2] = 1;
                o_ExecInter(in, dt);
                in[2] = k;
                return;
            }
        }
    }
    // P0-07 & VA-P1-11: downgrade swallow / proboscis interactions on puppets and partner mate copies to plain
    // contact push (1) so sAttach (+0x168/+0x36C/+0x370) never glue-locks them.
    if (in && in_cell() && in[2] != 1) {
        uint8_t* att = modes::cell_at(in[0]);
        uint8_t* vic = modes::cell_at(in[1]);
        const bool att_puppet = att && modes::cell_is_puppet(att);
        const bool vic_puppet = vic && modes::cell_is_puppet(vic);
        const bool att_mate = mate_copy_cell(att);
        const bool vic_mate = mate_copy_cell(vic);
        if (cell_logic::should_downgrade_attach_inter(in[2], att_puppet, att_mate, vic_puppet, vic_mate)) {
            if (vic_mate)
                mate_copy_refuse(vic);
            if (vic_puppet &&
                (in[2] == 9u || in[2] == 10u || in[2] == 11u || in[2] == 12u || in[2] == 13u) &&
                att == avatar() && !g_downed && C.puppet_owner) {
                int vo = C.puppet_owner(vic);
                if (vo >= 0) {
                    if (can_pvp_hurt(vo)) {
                        const bool is_prob = (in[2] == 11u || in[2] == 12u || in[2] == 13u);
                        int dmg = is_prob ? (a_GetDamage ? skg::cdecl_call<int>(a_GetDamage, att, vic) : 1) : 2;
                        send_pvp_hit(vo, dmg, is_prob ? 6 : 4);
                    } else if (rivals_active())
                        rivals_hint_declare_war(vo);
                }
            }
            uint32_t k = in[2];
            in[2] = 1;
            o_ExecInter(in, dt);
            in[2] = k;
            return;
        }
    }
    // BUG-0899: when a partner's puppet collides with our avatar under friendly fire, downgrade its attack
    // interaction here to a plain contact push (1); the partner's own machine decides and sends MSG_CELL_HIT.
    if (in && in_cell() && avatar() && in[1] == avatar_idx() && in[2] != 1) {
        uint8_t* att = modes::cell_at(in[0]);
        bool att_puppet = att && modes::cell_is_puppet(att);
        if (att_puppet) {
            uint32_t k = in[2];
            in[2] = 1;
            o_ExecInter(in, dt);
            in[2] = k;
            return;
        }
        // BUG-2254 / BUG-2253: downgrade predator swallow/proboscis interactions on an invulnerable or mating avatar
        if (in[2] >= 9u && in[2] <= 13u &&
            ((g_fix_spawn_invuln && avatar_invulnerable(avatar())) || avatar_mating_locked(avatar()))) {
            uint32_t k = in[2];
            in[2] = 1;
            o_ExecInter(in, dt);
            in[2] = k;
            return;
        }
        // BUG-1630: large predators swallowing the player avatar whole (kinds 9 / 10) bypass DamageCell / KillCell.
        // Route through go_down() so knockout triggers instead of instant death (normal death still runs if on cooldown / alone).
        if (cell_logic::ko_victim_swallow_block(g_fix_ko_swallow_victim, true, in[2], true, att_puppet) &&
            go_down(avatar())) {
            g_n.ko_victim_swallows_blocked++;
            uint32_t k = in[2];
            in[2] = 1;
            o_ExecInter(in, dt);
            in[2] = k;
            return;
        }
    }
    // VA-P1-09: scope Cell_IsDamageable puppet override only when our avatar interacts with a damageable War/FF puppet.
    if (in && in_cell() && avatar() && in[0] == avatar_idx()) {
        uint8_t* vic = modes::cell_at(in[1]);
        if (vic && is_pvp_puppet_damageable(vic)) {
            callguard::Depth ff_scope(cell_ff_damageable_depth);
            o_ExecInter(in, dt);
            return;
        }
    }
    o_ExecInter(in, dt);
}

// BUG-0827: Simulator::Cell::SwallowWhole 0xE7D880, cdecl void(cell* eater, cell* food, int foodType), plain ret
Swallow_t o_Swallow;
void SK_CDECL h_Swallow(uint8_t* eater, uint8_t* food, int type)
{
    if (mate_copy_refuse(food)) { // BUG-1432: nobody swallows a partner's mate whole
        detach_pair_attachments(eater, food);
        return;
    }
    if (in_cell() && food && food == avatar() &&
        ((g_fix_spawn_invuln && avatar_invulnerable(food)) || avatar_mating_locked(food))) {
        detach_pair_attachments(eater, food);
        return; // BUG-2253 / BUG-2254: protect avatar during spawn invuln / mating cutscene
    }
    if (in_cell() && food && C.puppet_owner) {
        int vo = C.puppet_owner(food);
        if (vo >= 0) {
            if (eater && eater == avatar()) {
                if (can_pvp_hurt(vo))
                    send_pvp_hit(vo, 2, 4);
                else if (rivals_active())
                    rivals_hint_declare_war(vo);
            }
            detach_pair_attachments(eater, food);
            return; // BUG-0899: never swallow a puppet locally
        }
        if (food == avatar() && eater && C.puppet_owner(eater) >= 0) {
            detach_pair_attachments(eater, food);
            return;
        }
    }
    if (g_fix_ko_swallow_victim && in_cell() && food && food == avatar() && go_down(food)) {
        g_n.ko_victim_swallows_blocked++;
        detach_pair_attachments(eater, food);
        return; // BUG-1630: defense-in-depth if SwallowWhole is reached directly on a knockout-eligible avatar
    }
    if (food && eater && in_cell() && is_guest() && eater == avatar() && g_host_of.count(F<uint32_t>(food, 0))) {
        g_swallowed[F<uint32_t>(food, 0)] = H->time_seconds();
        g_n.swallows_marked++;
        if (g_swallowed.size() > 256)
            g_swallowed.clear();
    }
    o_Swallow(eater, food, type);
}

AddFood_t o_AddFood;
// BUG-0633 / BUG-0316: AddFoodPoints called outside the cell step (a partner's meal or the host's total from the
// network, a console command; all on the main thread between steps) that crosses a world scale line (food 200, ...)
// leaves the avatar's lock bytes +0x16C / +0x178 / +0x17B / +0x17C set for good with the animation +0x18C back at
// 0 (the level-up animation 0x1D, 0xE72B40 -> 0xE599B0, never ends there); 0xE7B630 then collects no part token
// for the rest of the session, on both games after one shared level-up. The same level-up by a meal inside the
// step (AvatarEat) clears them within ~1.5 s. With cell.food_in_step the food changes from outside the game's
// own step are queued and applied at the start of the next cell step (h_WorldScale, first in SimUpdate 0xE7F3A0),
// where a meal would be; a change that waits longer than 0.5 s (no step: paused, away) is applied as before.
// Off: 0.7.9 (applied at once).
static bool g_fix_food_in_step = true;
COOP_FIX("cell.food_in_step", "BUG-0633 BUG-0316", g_fix_food_in_step, "cell: food from a partner or the host's total is added inside the cell step, so a level-up over a world scale line does not leave the avatar's locks set (no part token could be collected)");
std::vector<std::pair<double, std::function<void()>>> g_food_q;
bool in_cell();
void food_in_step(std::function<void()> f)
{
    if (!in_cell()) {
        f();
        return;
    }
    if (!g_fix_food_in_step && avatar()) {
        f();
        return;
    }
    g_food_q.push_back({H->time_seconds(), std::move(f)});
}
double g_test_food_hold_until; // tests (BUG-1431): no drain until then, as while the host's cell step does not run
void food_drain(bool late_only)
{
    // VA-P0-05: AddFoodPoints (EP1 0x00E7CE10) crashes +60.4 MB OOB when mAvatarCellIndex == 0.
    // Hold deferred food lambdas in g_food_q until in_cell() && avatar() != nullptr.
    const double now = H ? H->time_seconds() : 0.0;
    const double front_at = g_food_q.empty() ? 0.0 : g_food_q.front().first;
    if (!cell_logic::can_drain_food_queue(in_cell(), avatar() != nullptr, g_food_q.empty(), now,
                                          g_test_food_hold_until, late_only, front_at))
        return;
    auto q = std::move(g_food_q);
    g_food_q.clear();
    for (auto& e : q)
        e.second();
}
void SK_CDECL h_AddFood(int amount, bool plant)
{
    // VA-P0-05: refuse AddFoodPoints when in Cell without a live avatar (mAvatarCellIndex == 0).
    if (in_cell() && !avatar())
        return;
    // BUG-1469 (own progress, cell.level_together): an own meal over the next level line while a partner is still below
    // it waits (banked) until that partner gets there (the one pool is populated at the host's level); the network's
    // totals, the released bank and the test setups come with the food guard or the bypass
    if (!g_food_guard && amount > 0 && in_cell() && !dna_pace::g_bypass && !rivals_active()) {
        if (uint8_t* s = S()) {
            amount = own_progress::clip_meal(amount, F<int32_t>(s, 0x1C));
            if (amount <= 0)
                return;
        }
    }
    // BUG-0510: an own meal (AvatarEat 0xE7D070 -> AddFoodPoints) enters the shared food at the
    // party's pace (amount / N, the remainder kept; coop.cpp dna_pace_meal). The guest's game applies
    // and sends its share, the host adds a guest's meal whole: scaled once, where it was eaten
    if (!g_food_guard && amount > 0 && in_cell() && !dna_pace::g_bypass && !rivals_active() && C.pace_meal) {
        amount = C.pace_meal(amount);
        if (amount <= 0)
            return; // its share is still below one point (kept for the next meal)
    }
    uint8_t* a0 = in_cell() ? avatar() : nullptr;
    float before = a0 ? F<float>(a0, kTargetSize) : 0.f;
    o_AddFood(amount, plant);
    if (!g_food_guard && amount > 0 && in_cell()) { // our own avatar ate (AvatarEat 0xE7D070), not the network
        g_n.own_eats++;
        g_n.own_food += amount;
        uint8_t* s0 = S();
        trace::ev("eat", "own", "own cell ate +%d %s (total %d)", amount, plant ? "plant" : "meat",
                  s0 ? F<int32_t>(s0, 0x1C) : -1);
    }
    uint8_t* a = in_cell() ? avatar() : nullptr;
    if (a && a == a0 && g_body < 1.f) {
        // we ate: the small body grows back (50 points = full size). A meal over a level line made
        // the game resize the avatar for the new level inside AddFoodPoints (SetCellSize): that size
        // is the full one, not the small one (BUG-0041: it was divided by g_body again, up to 2x).
        float after = F<float>(a, kTargetSize);
        cell_logic::Body b = cell_logic::regrow(before, after, g_body, amount, g_fix_bodylevel);
        if (b.target != after && after > 0) {
            float k = b.target / after;
            F<float>(a, kTargetSize) = b.target;
            F<float>(a, 0xB8) *= k * k; // mass ~ size^2, as set_body
            F<float>(a, 0xBC) /= k * k;
        }
        g_body = b.factor;
        g_body_size = b.target;
    }
    if (g_solo && is_guest() && !g_food_guard && amount != 0 && in_cell()) {
        g_solo_food[plant ? 1 : 0] += amount; // BUG-0205: kept until the host is back
        return;
    }
    if (is_guest() && !g_food_guard && amount != 0 && in_cell()) {
        // AvatarEat runs before the food is removed (EatFood 0xE7DF40: OnEat, then DestroyCell):
        // h_Destroy takes it with the eaten cell, the tick sends what is left
        if (g_pend_food && g_pend_plant != plant)
            flush_food();
        g_pend_food += amount;
        g_pend_plant = plant;
    }
}

// Guest: interactions between two cells of the host's pool (mirror eats mirror food, mirror
// swallows mirror, the host's cell bumps into a mirror) are the host's business: it simulates them
// and the result arrives with the next state. Run here they made the guest report "eaten" to the
// host for cells nobody on the guest had touched, and the host destroyed them (docs/stability/cell.md).
// BUG-0307 diagnostics: where in the frame our own cell's state first stops being finite. The probes
// run at the start of the cell step (WorldScaleStep), around the own cell's collision pairs, after its
// soft-body step and after our guest tick; the first probe that sees a non-finite field logs the
// field mask, the probe and the last probe that saw it finite, with what was near.
bool fin(const float* v, int n)
{
    for (int i = 0; i < n; i++)
        if (!std::isfinite(v[i]))
            return false;
    return true;
}
unsigned cell_nonfinite(uint8_t* c)
{
    unsigned m = 0;
    if (!c)
        return 0;
    m |= fin((float*)(c + 0x4C), 3) ? 0 : NF_POS;
    m |= fin((float*)(c + 0x84), 3) ? 0 : NF_PREV;
    m |= fin((float*)(c + 0x90), 3) ? 0 : NF_VEL;
    m |= fin((float*)(c + 0x1C4), 3) ? 0 : NF_ACC;
    m |= fin((float*)(c + 0x5C), 9) ? 0 : NF_ROT;
    m |= fin((float*)(c + 0x24), 9) ? 0 : NF_SHAPE;
    m |= fin((float*)(c + 0x58), 1) && fin((float*)(c + 0xB4), 1) ? 0 : NF_SIZE;
    m |= fin((float*)(c + 0xB8), 2) ? 0 : NF_MASS; // mass, inverse mass
    int n = F<int>(c, 0x250);
    uint8_t* parts = G() ? F<uint8_t*>(G(), 0x4108) : nullptr;
    if (F<uint32_t>(c, 0x248) && parts && n > 1 && n <= 64)
        for (int i = 0; i < n; i++) {
            uint32_t k = F<uint32_t>(c, 0x254 + 4 * i);
            if (k >= 1500)
                continue;
            m |= fin((float*)(parts + 4 + 12 * (size_t)k), 3) ? 0 : NF_PPOS;
            m |= fin((float*)(parts + 0x4654 + 12 * (size_t)k), 3) ? 0 : NF_PVEL;
            m |= fin((float*)(parts + 0x11944 + 12 * (size_t)k), 3) ? 0 : NF_PGOAL;
        }
    return m;
}
static const char* g_own_ok_at = "-";
static unsigned g_own_nf;          // the mask at the last probe
uint32_t g_shared_parts;    // own particle indices also held by another cell (last scan)
static double g_shared_scan_at;
float g_last_dt;
void own_probe(const char* where, uint8_t* other)
{
    uint8_t* av = in_cell() ? avatar() : nullptr;
    if (!av)
        return;
    unsigned m = cell_nonfinite(av);
    if (!m) {
        g_own_nf = 0;
        g_own_ok_at = where;
        return;
    }
    if (g_own_nf) {
        g_own_nf = m;
        return;
    }
    g_own_nf = m;
    if (++g_n.own_nf_events > 20)
        return;
    // what was near: cells within 3 sizes, non-finite cells there, own particles shared with others
    auto* p = (float*)(av + 0x84); // the previous position (the current one may be NaN)
    float size = F<float>(av, kSize), r = std::isfinite(size) ? std::max(3.f * size, 2.f) : 2.f;
    int near_n = 0, near_bad = 0, zero_size = 0, shared = 0;
    std::unordered_set<uint32_t> own;
    int n = F<int>(av, 0x250);
    if (F<uint32_t>(av, 0x248) && n > 1 && n <= 64)
        for (int i = 0; i < n; i++)
            own.insert(F<uint32_t>(av, 0x254 + 4 * i));
    for_each_cell([&](uint8_t* c, uint32_t) {
        auto* q = (float*)(c + 0x4C);
        int cn = F<int>(c, 0x250);
        if (!own.empty() && F<uint32_t>(c, 0x248) && cn > 1 && cn <= 64)
            for (int i = 0; i < cn; i++)
                shared += own.count(F<uint32_t>(c, 0x254 + 4 * i)) ? 1 : 0;
        if (!std::isfinite(q[0]) || !std::isfinite(q[1])) {
            near_bad++;
            return;
        }
        if (fin(p, 2) && std::hypot(q[0] - p[0], q[1] - p[1]) < r) {
            near_n++;
            zero_size += F<float>(c, kSize) <= 1e-4f;
        }
    });
    char ob[160] = "";
    if (other)
        snprintf(ob, sizeof ob, " other=c%u %s pos=(%.2f %.2f) size=%.3f nf=0x%X dist=%.4f", F<uint32_t>(other, 0), kind_of(other),
                 F<float>(other, 0x4C), F<float>(other, 0x50), F<float>(other, kSize), cell_nonfinite(other),
                 std::hypot(F<float>(other, 0x4C) - p[0], F<float>(other, 0x50) - p[1]));
    H->log(M, SK_WARN,
           "coop: cell: own cell not finite (BUG-0307) at %s, finite at %s: mask=0x%X prev=(%.2f %.2f) size=%.3f dt=%.4f "
           "particles=%d near=%d (size 0: %d) non-finite cells=%d shared particles=%d mirrors=%u%s",
           where, g_own_ok_at, m, p[0], p[1], size, g_last_dt, n, near_n, zero_size, near_bad, shared,
           (unsigned)g_mirrors.size(), ob);
}
// own particle indices that another live cell holds too (once a second on the guest; logged when > 0)
void shared_parts_scan(double now)
{
    if (now - g_shared_scan_at < 1.0)
        return;
    g_shared_scan_at = now;
    uint8_t* av = avatar();
    int n = av ? F<int>(av, 0x250) : 0;
    if (!av || !F<uint32_t>(av, 0x248) || n < 2 || n > 64)
        return;
    std::unordered_set<uint32_t> own;
    for (int i = 0; i < n; i++)
        own.insert(F<uint32_t>(av, 0x254 + 4 * i));
    uint32_t shared = 0, holder = 0;
    for_each_cell([&](uint8_t* c, uint32_t idx) {
        int cn = F<int>(c, 0x250);
        if (!F<uint32_t>(c, 0x248) || cn < 2 || cn > 64)
            return;
        for (int i = 0; i < cn; i++)
            if (own.count(F<uint32_t>(c, 0x254 + 4 * i))) {
                shared++;
                holder = idx;
            }
    });
    if (shared && !g_shared_parts)
        H->log(M, SK_WARN, "coop: cell: %u of our own %d soft-body particles are held by another cell too (c%u) (BUG-0307)", shared, n,
               holder);
    g_shared_parts = shared;
}

uint32_t g_stack_idx; // tests: `coop.pool stack`
uint32_t g_stack2_a, g_stack2_nf;
std::vector<uint32_t> g_stack2; // the cells (the first is g_stack2_a)
float g_stack2_vmax;
int g_stack2_frames;
int g_stack_frames;
void stack_pair(uint8_t* av, uint8_t* other);
net::Vec3 first_sphere(uint8_t* c);
Pair_t o_Pair;
// what our cell does to creatures (tests: how often a player gets to bite): collision pairs of our
// cell with a creature, interaction events of kind 10 our cell started (Bite 0xE7B0A0)
Bite_t o_Bite;
bool SK_CDECL h_Bite(uint32_t att, uint32_t vic, void* p, void* d, int x, float dt)
{
    if (in_cell() && att == avatar_idx()) {
        if (g_downed) { // BUG-0509: a knocked-out mouth does not bite
            g_n.ko_bites_blocked++;
            return false;
        }
        g_n.bite_events++;
        // VA-P1-09: scope Cell_IsDamageable puppet override strictly to our avatar biting a War/FF puppet.
        uint8_t* vc = modes::cell_at(vic);
        if (vc && is_pvp_puppet_damageable(vc)) {
            callguard::Depth ff_scope(cell_ff_damageable_depth);
            return o_Bite(att, vic, p, d, x, dt);
        }
    }
    return o_Bite(att, vic, p, d, x, dt);
}

// VA-P1-09: Spike (verified EP1 0x00E7B280, Event 4 callback, cdecl bool(void* msg, float dt),
// att = *(u32*)(msg+0x28), vic = *(u32*)(msg+0x2C)). Scope Cell_IsDamageable puppet override strictly
// to our avatar spiking a War/FF puppet (and block downed avatar spikes).
Spike_t o_Spike;
bool SK_CDECL h_Spike(uint8_t* msg, float dt)
{
    if (!o_Spike)
        return false;
    if (in_cell() && msg && skg::readable(msg + 0x28, 8)) {
        const uint32_t att = F<uint32_t>(msg, 0x28);
        const uint32_t vic = F<uint32_t>(msg, 0x2C);
        if (att == avatar_idx()) {
            if (g_downed) {
                g_n.ko_bites_blocked++;
                return false;
            }
            uint8_t* vc = modes::cell_at(vic);
            if (vc && is_pvp_puppet_damageable(vc)) {
                callguard::Depth ff_scope(cell_ff_damageable_depth);
                return o_Spike(msg, dt);
            }
        }
    }
    return o_Spike(msg, dt);
}

// VA-P2-03: sCreateLeakAttachment (verified EP1 0x00E76AF0, cdecl u32(cell* vic, const float* pos, u32 src_lvl,
// void* res1b, int attach_idx)). Suppress unmirrored local 0x1B leak attachments on Guest Host mirrors;
// Host spawns the authoritative synced leak attachment in guest_attack below.
CreateLeakAttachment_t o_CreateLeakAttachment;
uint32_t SK_CDECL h_CreateLeakAttachment(uint8_t* vic, const float* pos, uint32_t src_lvl, void* res, int attach_idx)
{
    if (!o_CreateLeakAttachment)
        return 0;
    if (in_cell() && is_guest() && !g_solo && vic && skg::readable(vic, 4) && g_host_of.count(F<uint32_t>(vic, 0)))
        return 0;
    return o_CreateLeakAttachment(vic, pos, src_lvl, res, attach_idx);
}

// BUG-0714 (class BUG-0428): the host applied a guest's bites by hand: a copy of DamageCell's gate and
// `hp -= dmg` (MSG_CELL_HIT), `hp = 0` and BreakOrSwallow (ACT_BREAK). What the game does around a bite was
// lost: the bitten creature's hurt animation (PlayAnimation 0x10 and its event 2, whose end runs the
// after-hurt reaction), Bite's hurt marks (+0x178 on both cells), the victim's and the attacker's AI
// reactions (0xE57910 / 0xE576F0), and Bite's own rule for a lethal bite (BreakOrSwallow only when the
// damage reaches the victim's hp in the host's game, docs/re/cell.md#cell-guest-hit-game). Now the host
// replays the guest's attack through the game's own function with the guest's puppet as the attacker:
// a hit (MSG_CELL_HIT: a bite's non-lethal DamageCell, spikes, electric, poison) through DamageCell 0xE7A7C0,
// the lethal bite (ACT_BREAK) through Bite 0xE7B0A0; the damage is the guest's (GetDamageAmount answers it for that pair, the
// puppet's own table value is not the guest's) and a kill counts as the player's (KillCell's byPlayer).
// A mouth's chunk (type 6) stays as it was: EatChunk itself writes the hp (no gate, no animation).
// A knocked-out guest's attack is refused for every message (KO_OUT; before, only MSG_CELL_HIT).
// Old (`coop.fix cell.guest_hit_game off`): the hand-made path.
bool g_fix_guest_hit_game = true;
COOP_FIX("cell.guest_hit_game", "BUG-0714", g_fix_guest_hit_game, "cell: the host applies a guest's bite or hit through the game's Bite / DamageCell with the guest's cell as the attacker (hurt animation, the game's lethal-bite rule), not a hand-made hp change");
static struct {
    uint8_t* att = nullptr;
    uint8_t* vic = nullptr;
    int dmg = 0;
} g_forced;                         // the damage GetDamageAmount answers for the guest's attack being replayed
uint32_t g_guest_attack_types[8]; // tests
GetDamage_t o_GetDamage;
int SK_CDECL h_GetDamage(uint8_t* att, uint8_t* vic)
{
    if (t_modsdk_cell_dmg.active && att == t_modsdk_cell_dmg.att && vic == t_modsdk_cell_dmg.vic)
        return t_modsdk_cell_dmg.dmg;
    if (g_forced.att && att == g_forced.att && vic == g_forced.vic)
        return g_forced.dmg;
    return o_GetDamage(att, vic);
}
// host: the guest's cell pc attacked our cell c with dmg of damage type t (lethal: the guest's game broke
// it). False when the game's functions are missing (the caller then takes the old path).
bool guest_attack(uint32_t from, uint8_t* c, uint8_t* pc, int dmg, int t, bool lethal)
{
    if (!g_fix_guest_hit_game || !c || !pc || !o_DamageCell || !o_Bite || !o_GetDamage)
        return false;
    net::Vec3 cp = pos_of(c), pp = pos_of(pc);
    float dx = cp.x - pp.x, dy = cp.y - pp.y, l = std::max(0.001f, std::sqrt(dx * dx + dy * dy));
    float dir[3] = {dx / l, dy / l, 0}, at[3] = {cp.x, cp.y, cp.z};
    int hp0 = F<int>(c, kHp);
    g_forced.att = pc;
    g_forced.vic = c;
    g_forced.dmg = lethal ? std::max(dmg, hp0) : dmg;
    {
        callguard::Hold in_guest_attack(g_in_guest_attack);
        // A MSG_CELL_HIT is what the guest's DamageCell decided (a bite's non-lethal part, spikes, a test's hit on any
        // kind): DamageCell here, whose gate spares what IsDamageable refuses (BUG-0240). The lethal bite (ACT_BREAK)
        // is Bite's other branch: Bite here, with the damage raised to the victim's hp.
        if (lethal) // Bite negates its direction for DamageCell (it is the bite's, from the victim)
            o_Bite(F<uint32_t>(pc, 0), F<uint32_t>(c, 0), at, dir, 0, 1.f / 30.f);
        else {
            float back[3] = {-dir[0], -dir[1], 0};
            o_DamageCell(c, pc, back, t, 0, 1.f / 30.f);
        }
    }
    g_forced.att = g_forced.vic = nullptr;
    g_n.guest_attacks++;
    g_guest_attack_types[(lethal ? 4 : t) & 7]++;
    bool died = F<uint8_t>(c, kDying) || F<uint8_t>(c, kDead) || F<int>(c, kHp) <= 0;
    bool hurt = died || F<int>(c, kHp) < hp0;
    // VA-P2-03: Host guest_attack calls DamageCell directly for non-lethal bites (4) & spikes (5), skipping
    // Bite/Spike's ScaleDiff >= 3 -> sCreateLeakAttachment(c, at, LevelOfFood(food), GetSpecialRes(0x1B), -1) path.
    if (o_CreateLeakAttachment && a_GetSpecialRes && a_LevelOfFood && S()) {
        int remote_lvl = remote_level_for((uint8_t)from);
        int sdiff = (remote_lvl >= 0)
                        ? cell_logic::scale_diff_levels(remote_lvl, F<int>(c, kLevel))
                        : (a_ScaleDiff ? skg::cdecl_call<int>(a_ScaleDiff, pc, c)
                                       : cell_logic::scale_diff_levels(F<int>(pc, kLevel), F<int>(c, kLevel)));
        if (cell_logic::should_spawn_epic_leak(lethal, hurt, died, t, sdiff)) {
            int food = F<int32_t>(S(), 0x1C);
            if (rivals_active() && from < 8) {
                int rf = rivals_reported_food((uint8_t)from);
                if (rf >= 0)
                    food = rf;
            }
            using LevelOfFood_t = uint32_t(__fastcall*)(int, int);
            uint32_t src_lvl = ((LevelOfFood_t)a_LevelOfFood)(0, std::clamp(food, 0, 1000));
            void* res1b = skg::cdecl_call<void*>(a_GetSpecialRes, 0x1B);
            if (res1b)
                o_CreateLeakAttachment(c, at, src_lvl, res1b, -1);
        }
    }
    g_n.guest_attacks_spared += !hurt;
    g_n.guest_attack_kills += died;
    trace::ev("bite", hurt ? "applied" : "spared", "from %u c%u (%s) dmg=%d type=%d%s through the game: hp %d -> %d%s anim=%X", from,
              F<uint32_t>(c, 0), kind_of(c), dmg, t, lethal ? " lethal" : "", hp0, F<int>(c, kHp), died ? " killed" : "",
              F<uint32_t>(c, 0x1B0));
    return true;
}
// host: a knocked-out guest bites nothing (BUG-0509): an old guest, or an attack in flight
bool guest_knocked_out(uint32_t from)
{
    auto ko = g_ko.find(from);
    return ko != g_ko.end() && ko->second.state == KO_OUT;
}
void SK_CDECL h_Pair(uint8_t* a, uint8_t* b, float dt)
{
    if (in_cell() && a && b && (a == avatar() || b == avatar()) && !strcmp(kind_of(a == avatar() ? b : a), "creature"))
        g_n.creature_pairs++;
    if (in_cell() && (modes::cell_is_puppet(a) || modes::cell_is_puppet(b) || mate_copy_cell(a) || mate_copy_cell(b))) {
        // BUG-0899: with Cell friendly fire on, let our live avatar collide with a live partner puppet so the
        // game's jaw/spike collision rules run and send MSG_CELL_HIT; NPC-puppet and mate pairs stay skipped.
        uint8_t* av = avatar();
        uint8_t* pup = (a == av && modes::cell_is_puppet(b)) ? b : (b == av && modes::cell_is_puppet(a)) ? a : nullptr;
        if (pup && !g_downed && !mate_copy_cell(a) && !mate_copy_cell(b) && is_pvp_puppet_damageable(pup)) {
            g_n.own_pairs++;
            uint8_t saved_invuln = F<uint8_t>(pup, kInvuln);
            int saved_hp = F<int>(pup, kHp);
            const bool use_ledger = game::lend_ledger_on();
            size_t mark = 0;
            if (use_ledger) {
                mark = game::swap_open(game::swap_undo_u8, pup + kInvuln, saved_invuln, "cell pvp puppet invuln");
                game::swap_open(game::swap_undo_u32, pup + kHp, (uintptr_t)(uint32_t)saved_hp, "cell pvp puppet hp");
                game::swap_open(game::swap_undo_u8, pup + kDead, 0u, "cell pvp puppet dead");
                game::swap_open(game::swap_undo_u8, pup + kDying, 0u, "cell pvp puppet dying");
            }
            F<uint8_t>(pup, kInvuln) = 0;
            own_probe("before a collision", pup);
            {
                callguard::Depth ff_scope(cell_ff_damageable_depth);
                o_Pair(a, b, dt);
            }
            F<uint8_t>(pup, kInvuln) = saved_invuln;
            F<int>(pup, kHp) = saved_hp;
            F<uint8_t>(pup, kDead) = 0;
            F<uint8_t>(pup, kDying) = 0;
            if (use_ledger)
                game::swap_close(mark, 4);
            own_probe("collision", pup);
            return;
        }
        // B10.2: when actively swimming into a neutral/allied rival in Cell Rivals, show a rate-limited war hint.
        if (pup && av && !g_downed && rivals_active() && !mate_copy_cell(a) && !mate_copy_cell(b) &&
            !F<uint8_t>(pup, kDead) && !F<uint8_t>(pup, kDying) && F<int>(pup, kHp) > 0 &&
            !rivals_wscale_puppet_unsafe(pup) && C.puppet_owner) {
            int vo = C.puppet_owner(pup);
            float spd = std::hypot(F<float>(av, kVel), F<float>(av, kVel + 4));
            if (vo >= 0 && std::isfinite(spd) && spd > 0.5f && !can_pvp_hurt(vo))
                rivals_hint_declare_war(vo);
        }
        // a partner's cell is a picture of a cell simulated on its owner's machine: here nothing eats
        // it, swallows it or is eaten by it (the owner's own game does that, with our cells mirrored)
        g_n.pairs_skipped++;
        return;
    }
    if (is_guest() && in_cell() && !g_solo) { // BUG-0205: our own pool while the host is away: every pair
        uint8_t* av = avatar();
        if (a != av && b != av) {
            g_n.pairs_skipped++;
            return;
        }
        uint8_t* other = a == av ? b : a;
        if (other) {
            double now = H->time_seconds();
            g_touched[F<uint32_t>(other, 0)] = now;
            if (g_touched.size() > 256) // forget old touches
                for (auto it = g_touched.begin(); it != g_touched.end();)
                    it = now - it->second > 1.0 ? g_touched.erase(it) : std::next(it);
        }
    }
    uint8_t* av = avatar();
    bool mine = av && (a == av || b == av);
    if (mine)
        g_n.own_pairs++;
    if (g_stack2_frames > 0 && (F<uint32_t>(a, 0) == g_stack2_a || F<uint32_t>(b, 0) == g_stack2_a))
        g_n.stack2_pairs++;
    if (mine)
        stack_pair(av, a == av ? b : a);
    if (mine)
        own_probe("before a collision", a == av ? b : a);
    o_Pair(a, b, dt);
    if (mine)
        own_probe("collision", a == av ? b : a);
}

// ---- the Cell audit fixes of 0.7.17 (BUG-1507..1514): their switches and counters, one line of `coop.pool` ----
unsigned g_partner_scaled;
extern unsigned g_breaking_refused, g_shadow_counted, g_elsewhere_spend_held, g_elsewhere_spend_refused, g_owed_dropped,
    g_mate_elsewhere_refused, g_mate_elsewhere_held;
extern bool g_fix_breaking_dying, g_fix_shadow_empty;
std::string audit_status()
{
    char b[520];
    snprintf(b, sizeof b,
             "cell_audit: elsewhere_spend=%d held=%u refused=%u owed_dropped=%u mate_held=%u mate_refused=%u "
             "ko_partner_clouds=%d partner_clouds_down=%u breaking=%d breaking_refused=%u shadow_empty=%d shadow_counted=%u "
             "partner_scaled=%u own_cloud=%d own_cloud_refused=%u plant_shrink=%d shrinks_sent=%u shrinks_old_host=%u "
             "shrinks_applied=%u shrinks_refused=%u\n",
             (int)g_fix_elsewhere_spend, g_elsewhere_spend_held, g_elsewhere_spend_refused, g_owed_dropped, g_mate_elsewhere_held,
             g_mate_elsewhere_refused, (int)g_fix_ko_partner_clouds, g_partner_clouds_while_down, (int)g_fix_breaking_dying,
             g_breaking_refused, (int)g_fix_shadow_empty, g_shadow_counted, g_partner_scaled, (int)g_fix_own_cloud,
             g_own_cloud_refused, (int)g_fix_plant_shrink, g_shrinks_sent, g_shrinks_old_host, g_shrinks_applied, g_shrinks_refused);
    return b;
}

} // namespace cellsync
