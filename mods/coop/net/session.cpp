#include "session.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <thread>

#include "fixes.h"
#include "ipmask.h"
#include "compat.h"
#include "manifest.h"
#include "packet.h"
#include "../../../updater/sha256.h"

namespace net {

std::string join_proof(uint32_t conn_id, const std::string& password)
{
    Writer w;
    w.u32(conn_id);
    if (!password.empty())
        w.raw(password.data(), password.size());
    return upd::sha256_hex(w.data);
}

static bool proof_equal(const std::string& a, const std::string& b)
{
    if (a.size() != b.size() || a.empty())
        return false;
    uint8_t diff = 0;
    for (size_t i = 0; i < a.size(); i++)
        diff |= (uint8_t)(a[i] ^ b[i]);
    return diff == 0;
}

static constexpr size_t kVersionMax = 120; // BUG-0774: a peer's version text ("coop X, SporeKit Y, <build> <hash>")

__attribute__((format(printf, 2, 3))) static void logf(const Session::Callbacks& cb, const char* fmt, ...)
{
    if (!cb.log)
        return;
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    cb.log(b);
}

// a connection id that differs from the previous ones of this process (and of other processes)
static uint32_t new_conn_id(uint32_t now, uint32_t salt)
{
    static uint64_t counter = 0;
    uint64_t x = ((uint64_t)now << 32) ^ salt ^ (++counter * 0x9E3779B97F4A7C15ull) ^ (uint64_t)(uintptr_t)&counter;
    x ^= x >> 30;
    x *= 0xBF58476D1CE4E5B9ull;
    x ^= x >> 27;
    x *= 0x94D049BB133111EBull;
    x ^= x >> 31;
    return (uint32_t)x ? (uint32_t)x : 1u;
}

bool Session::host(uint16_t port, const std::string& name, std::string& err)
{
    restart_leave();
    gen_++;
    if (!tr_->open(port, &err))
        return false;
    role_ = Role::Host;
    my_id_ = 0;
    my_name_ = name;
    welcomed_ = true;
    seen_names_.clear();
    seen_tokens_.clear();
    host_mode_seen_ = 0; // B6: the first update() checks the stage
    host_state_seen_ = false;
    dropped_names_.clear();
    lan_id_ = new_conn_id(now(), tr_->local_port() ^ 0x4C414E00u); // BUG-0210: new per hosted game
    logf(cb, "hosting on UDP port %u", tr_->local_port());
    return true;
}

struct Session::Lookup {
    std::string host;
    std::atomic<bool> done{false};
    bool ok = false;
    uint32_t ip = 0;
    std::string err;
};

static bool spawn_std_thread(void (*fn)(void*), void* arg)
{
    try {
        std::thread(fn, arg).detach();
        return true;
    } catch (...) {
        return false;
    }
}
SpawnFn g_spawn_thread = spawn_std_thread;

// the worker: owns one reference to the lookup; the session may have dropped its own already
static void lookup_main(void* arg)
{
    auto* ref = static_cast<std::shared_ptr<Session::Lookup>*>(arg);
    Session::Lookup& l = **ref;
    l.ok = Endpoint::resolve_name(l.host, l.ip, l.err);
    l.done.store(true, std::memory_order_release);
    delete ref;
}

bool Session::join(const std::string& addr, const std::string& name, std::string& err)
{
    restart_leave();
    gen_++;
    Endpoint ep;
    std::string host_name;
    if (g_fix.async_resolve) {
        // BUG-0204: a numeric address is parsed here; a name is looked up on a worker thread and
        // the join goes on in update(), so a slow name server does not stop the game's frames
        if (!Endpoint::parse_numeric(addr, kDefaultPort, ep, err, &host_name) && host_name.empty())
            return false;
    } else if (!Endpoint::parse(addr, kDefaultPort, ep, err)) // the old way: blocks in the click
        return false;
    if (!tr_->open(0, &err))
        return false;
    role_ = Role::Client;
    my_name_ = name;
    welcomed_ = false;
    in_welcome_ = false;
    welcome_world_ = 0;
    host_mode_seen_ = 0;
    host_state_seen_ = false;
    join_started_ = now();
    if (!host_name.empty()) {
        auto l = std::make_shared<Lookup>();
        l->host = host_name;
        auto* ref = new std::shared_ptr<Lookup>(l);
        if (!g_spawn_thread(lookup_main, ref)) {
            delete ref;
            leave("lookup thread");
            err = "cannot start the name lookup";
            return false;
        }
        lookup_ = l;
        lookup_port_ = ep.port;
        lookup_started_ = join_started_;
        logf(cb, "looking up a host name (%u characters) ...", (unsigned)host_name.size());
        return true;
    }
    start_hello(ep, join_started_);
    return true;
}

void Session::start_hello(const Endpoint& ep, uint32_t now)
{
    join_started_ = now;
    auto p = std::make_unique<Peer>();
    p->id = 0;
    p->conn.remote = ep;
    p->conn.conn_id = new_conn_id(join_started_, tr_->local_port());
    p->conn.created_ms = p->conn.last_recv_ms = join_started_;
    Hello h;
    h.build = build;
    h.name = my_name_;
    h.ext = send_caps;
    p->conn.seq32_pending = h.ext && (h.caps & CAP_SEQ32);
    h.version = version;
    h.has_token = rejoin_token != 0;
    h.token = rejoin_token;
    h.has_resume_receipt = resume_receipt != 0; // BUG-0869
    h.resume_receipt = resume_receipt;
    h.families = families; // B6 (BUG-1137)
    if (!send_families)
        h.caps &= ~(uint32_t)CAP_FAMILIES;
    if (g_fix.session_password && !password.empty()) { // BUG-0867: connection-bound password proof
        h.has_join_proof = true;
        h.join_proof = join_proof(p->conn.conn_id, password);
    }
    if (send_caps && send_mods && mods_digest) {
        h.has_mods = true;
        h.mods = mods_digest();
    }
    Writer w;
    h.write(w);
    if (!test_hello.empty()) // test seam (BUG-1281): another program's HELLO bytes
        w.data = test_hello;
    p->conn.send_reliable(MSG_HELLO, w);
    // BUG-1005: the host splits a WELCOME longer than one packet for a guest that announced CAP_SPLIT (in this HELLO):
    // join its pieces (an older host never splits). WELCOME then sets what the host announced
    p->conn.peer_split = g_fix.welcome_split && h.ext && (h.caps & CAP_SPLIT);
    peers_.push_back(std::move(p));
    logf(cb, "joining %s ...", ep.masked().c_str());
}

bool Session::poll_lookup(uint32_t now)
{
    if (!lookup_->done.load(std::memory_order_acquire)) {
        if (now - lookup_started_ > kLookupTimeoutMs) {
            std::string host = lookup_->host;
            leave("lookup timeout");
            if (cb.disconnected)
                cb.disconnected("cannot resolve " + host + " (the name server does not answer)");
        }
        return false;
    }
    std::shared_ptr<Lookup> l = std::move(lookup_);
    if (!l->ok) {
        leave("lookup failed");
        if (cb.disconnected)
            cb.disconnected(l->err);
        return false;
    }
    Endpoint ep;
    ep.ip = l->ip;
    ep.port = lookup_port_;
    start_hello(ep, now);
    return true;
}

// BUG-0861: host() or join() called from a callback while a packet is delivered (cb.connected, cb.player_leave,
// cb.custom ...). The old session used to be left only later, by the deferred leave at the end of the delivery,
// which then closed the NEW session (its socket, its peers, role None). Now the old session ends here: BYE to its
// peers, the transport closed; the peers are kept alive (zombies_) until the Connection being run returns from
// on_packet (BUG-0029), the rest of that packet is not delivered (gen_ changed), a pending leave and its
// cb.disconnected of the old session are dropped (the caller started a new session on purpose).
// `coop.fix net.restart_gen off`: as before (the deferred leave tears the new session down).
void Session::restart_leave()
{
    if (!delivering_ || !g_fix.restart_gen) {
        leave("restart");
        return;
    }
    if (!pending_disc_.empty())
        logf(cb, "a new session starts inside a callback: the old one's end ('%s') is not reported", pending_disc_.c_str());
    leave_pending_ = false;
    pending_why_.clear();
    pending_disc_.clear();
    end_session("restart");
}

void Session::leave(const char* why)
{
    if (role_ == Role::None)
        return;
    if (delivering_) {
        // inside Connection::on_packet: freeing the peers now frees the Connection that is still
        // running (BUG-0029); update() leaves as soon as the packet is done
        if (!leave_pending_)
            pending_why_ = why ? why : "left";
        leave_pending_ = true;
        return;
    }
    end_session(why);
}

void Session::end_session(const char* why)
{
    if (role_ == Role::None)
        return;
    leave_pending_ = false;
    gen_++;
    lookup_.reset(); // a lookup still running ends on its own (the worker holds its own reference)
    uint32_t now = this->now();
    for (auto& p : peers_) {
        // unreliable, in three packets: a reliable BYE waited behind any earlier lost message (and
        // was sent once), so over a lossy link the other side often never saw it
        Writer w;
        w.u8(0);
        std::vector<uint8_t> pkt;
        for (int i = 0; i < 3; i++) {
            p->conn.send_unreliable(MSG_BYE, w, true);
            if (p->conn.build_packet(now + 1000, pkt))
                tr_->send_to(p->conn.remote, pkt.data(), pkt.size());
        }
    }
    if (delivering_) // BUG-0861: the Connection whose packet is being delivered must outlive on_packet
        for (auto& p : peers_)
            zombies_.push_back(std::move(p));
    peers_.clear();
    roster_.clear();
    pose_ms_ = {};
    retired_.clear();
    tr_->close();
    role_ = Role::None;
    welcomed_ = false;
    in_welcome_ = false;
    welcome_world_ = 0;
    logf(cb, "session closed (%s)", why);
}

Peer* Session::find_peer(const Endpoint& e)
{
    for (auto& p : peers_)
        if (p->conn.remote == e)
            return p.get();
    return nullptr;
}

bool Session::retired(uint32_t conn) const
{
    return std::find(retired_.begin(), retired_.end(), conn) != retired_.end();
}

uint8_t Session::alloc_id() const
{
    for (uint8_t id = 1; id < kMaxPlayers; id++) {
        bool used = false;
        for (auto& p : peers_)
            if (p->accepted && p->id == id)
                used = true;
        if (!used)
            return id;
    }
    return 0xFF;
}

bool Session::peer_families(uint8_t id, bool& has, std::vector<FamilyRev>& out) const
{
    if (role_ != Role::Host)
        return false;
    for (auto& p : peers_)
        if (p->accepted && p->id == id) {
            has = p->has_families;
            out = p->families;
            return true;
        }
    return false;
}

bool Session::peer_resume_receipt(uint8_t id, uint64_t& receipt) const
{
    receipt = 0;
    if (role_ != Role::Host)
        return false;
    for (auto& p : peers_)
        if (p->accepted && p->id == id) {
            if (p->has_resume_receipt && p->resume_receipt != 0) {
                receipt = p->resume_receipt;
                return true;
            }
            return false;
        }
    return false;
}

bool Session::host_families(bool& has, std::vector<FamilyRev>& out) const
{
    if (role_ != Role::Client || !welcomed_)
        return false;
    for (auto& p : peers_)
        if (p->accepted && p->id == 0) {
            has = p->has_families;
            out = p->families;
            return true;
        }
    return false;
}

bool Session::peer_mods(uint8_t id, bool& has, ModHandshakeDigest& out) const
{
    if (role_ != Role::Host)
        return false;
    for (auto& p : peers_)
        if (p->accepted && p->id == id) {
            has = p->has_mods;
            out = p->mods;
            return true;
        }
    return false;
}

bool Session::host_mods(bool& has, ModHandshakeDigest& out) const
{
    if (role_ != Role::Client || !welcomed_)
        return false;
    for (auto& p : peers_)
        if (p->accepted && p->id == 0) {
            has = p->has_mods;
            out = p->mods;
            return true;
        }
    return false;
}

std::string Session::name_of(uint8_t id) const
{
    if (id == my_id_ && role_ != Role::None)
        return my_name_;
    if (role_ == Role::Host) {
        for (auto& p : peers_)
            if (p->accepted && p->id == id)
                return p->name;
    } else {
        for (auto& r : roster_)
            if (r.id == id)
                return r.name;
    }
    return "player" + std::to_string(id);
}

std::string Session::player_key(uint8_t id) const
{
    if (role_ == Role::None)
        return "";
    if (role_ == Role::Host && id != my_id_) {
        for (auto& p : peers_)
            if (p->accepted && p->id == id) {
                if (!p->has_token)
                    return p->name_key();
                // splitmix64 finalizer: the token itself never leaves the session (logs, status, other players)
                uint64_t x = p->token ^ 0x5C0F7E11ull;
                x = (x ^ (x >> 30)) * 0xBF58476D1CE4E5B9ull;
                x = (x ^ (x >> 27)) * 0x94D049BB133111EBull;
                x ^= x >> 31;
                char b[24];
                snprintf(b, sizeof b, "t:%016llx", (unsigned long long)x);
                return b;
            }
        return "";
    }
    if (id == my_id_)
        return "n:" + my_name_;
    for (auto& r : roster_)
        if (r.id == id)
            return "n:" + r.name;
    return "";
}

std::vector<PlayerInfo> Session::players() const
{
    std::vector<PlayerInfo> v;
    if (role_ == Role::Host) {
        v.push_back({0, my_name_, version});
        for (auto& p : peers_)
            if (p->accepted)
                v.push_back({p->id, p->name, p->version});
    } else if (role_ == Role::Client) {
        v = roster_;
        bool self = false;
        for (auto& r : v)
            if (r.id == my_id_)
                self = true;
        if (!self && welcomed_)
            v.push_back({my_id_, my_name_, version});
    }
    return v;
}

int Session::rtt_of(uint8_t id) const
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client))
            return (int)p->conn.rtt_ms;
    return -1;
}

float Session::rtt_quantile_of(uint8_t id, float q) const
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client))
            return p->conn.rtt_quantile(q);
    return -1.f;
}

bool Session::link_of(uint8_t id, Link& out) const
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client)) {
            out.rtt_ms = (int)p->conn.rtt_ms;
            out.sent = p->conn.stats.packets_sent;
            out.resends = p->conn.stats.resends;
            out.silent_ms = now() - p->conn.last_recv_ms;
            out.pending = (uint32_t)p->conn.pending_reliable();
            return true;
        }
    return false;
}

bool Session::rel_prefix_end(uint8_t id, uint32_t& conn_id, uint64_t& end) const
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client)) {
            conn_id = p->conn.conn_id;
            end = p->conn.rel_prefix_end();
            return true;
        }
    return false;
}

bool Session::rel_prefix_status(uint8_t id, uint32_t conn_id, uint64_t end, bool& acked) const
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client)) {
            if (p->conn.conn_id != conn_id)
                return false;
            acked = p->conn.rel_prefix_acked(end);
            return true;
        }
    return false;
}

std::string Session::host_address() const
{
    return role_ == Role::Client && !peers_.empty() ? peers_[0]->conn.remote.str() : std::string();
}

std::string Session::status() const
{
    char b[256];
    std::string s;
    if (role_ == Role::None)
        return "offline\n";
    if (role_ == Role::Host)
        snprintf(b, sizeof b, "host port=%u players=%d/%d%s\n", tr_->local_port(),
                 (int)players().size(), max_players,
                 (g_fix.session_password && !password.empty()) ? " password=yes" : "");
    else
        snprintf(b, sizeof b, "client id=%u %s\n", my_id_, welcomed_ ? "connected" : "connecting");
    s += b;
    uint32_t now = this->now();
    for (auto& p : peers_) {
        snprintf(b, sizeof b, "  [%u] %-16s %s rtt=%.0fms last=%ums sent=%u recv=%u acked=%u resend=%u pending=%u\n",
                 p->id, p->name.c_str(), p->conn.remote.masked().c_str(), p->conn.rtt_ms,
                 now - p->conn.last_recv_ms, p->conn.stats.packets_sent, p->conn.stats.packets_recv,
                 p->conn.stats.acked, p->conn.stats.resends, (unsigned)p->conn.pending_reliable());
        s += b;
    }
    if (role_ == Role::Host && (disc_refused_ || halfopen_refused_ || halfopen_evicted_ || replace_refused_)) { // BUG-0776, BUG-0778
        snprintf(b, sizeof b, "refused: discovery=%u (answered %u) no_hello=%u half_open_evicted=%u replace=%u\n", disc_refused_,
                 disc_answered_, halfopen_refused_, halfopen_evicted_, replace_refused_);
        s += b;
    }
    if (role_ == Role::Host) { // BUG-1108: the peaks of this session against the limits, and the drops
        snprintf(b, sizeof b, "limits: queue_peak=%zu/%zu relay_peak=%llu in_peak=%llu (1 s) budget=%u/s+%u drops: queue=%u relay=%u kicked=%u\n",
                 lim_.queue_peak, queue_cap, (unsigned long long)lim_.relay_peak, (unsigned long long)lim_.in_peak, relay_rate,
                 relay_burst, lim_.queue_drops, lim_.relay_drops, lim_.kicks);
        s += b;
    }
    if (recv_skipped_) { // BUG-1007
        snprintf(b, sizeof b, "datagrams skipped (too big): %u\n", recv_skipped_);
        s += b;
    }
    for (auto& p : peers_)
        if (p->conn.stats.unrel_too_big) { // BUG-0612
            snprintf(b, sizeof b, "peer %u: unreliable_too_big=%u (last type %u, %u bytes)\n", p->id, p->conn.stats.unrel_too_big,
                     p->conn.stats.unrel_too_big_type, p->conn.stats.unrel_too_big_size);
            s += b;
        }
    // BUG-0219: a line of its own after the session block, never inside a peer line
    for (auto& p : peers_)
        if ((p->accepted || role_ == Role::Client) && !p->conn.peer_split) {
            snprintf(b, sizeof b, "older peer %u: too_big_old=%u frag_lost=%u\n", p->id,
                     p->conn.stats.too_big_old, p->conn.stats.frag_lost);
            s += b;
        }
    // B6 (BUG-1137): the versions and message family revisions of this game and of every peer (also in every report's
    // state), the direction gate's drops and the refused joins (BUG-1136)
    s += "versions: this game " + (version.empty() ? std::string("?") : version) + "; wire " + compat::families_text(families) + "\n";
    for (auto& p : peers_)
        if (p->accepted || role_ == Role::Client)
            s += "versions: peer " + std::to_string(p->id) + " " + (p->version.empty() ? std::string("unknown (before 0.7.4)") : p->version) +
                 "; wire " + compat::families_text(p->families, p->has_families) + "\n";
    if (dir_drops_ || compat_refused_) {
        snprintf(b, sizeof b, "manifest: dir_drops=%u compat_refused=%u\n", dir_drops_, compat_refused_);
        s += b;
    }
    return s;
}

void Session::broadcast_reliable(uint8_t type, const Writer& w, int except_id)
{
    for (auto& p : peers_)
        if (p->accepted && (int)p->id != except_id) {
            p->conn.send_reliable(type, w);
            charge(w.size());
        }
}

bool Session::send_reliable_to(uint8_t id, uint8_t type, const Writer& w)
{
    for (auto& p : peers_)
        if ((p->accepted || role_ == Role::Client) && p->id == id) {
            p->conn.send_reliable(type, w);
            charge(w.size());
            return true;
        }
    return false;
}

void Session::send_event(uint8_t type, const Writer& w)
{
    for (auto& p : peers_)
        if (p->accepted || role_ == Role::Client) {
            p->conn.send_reliable(type, w);
            charge(w.size());
        }
}

// BUG-1108: what the host queues while it handles a guest's message (a relay, an answer) is that guest's doing
void Session::charge(size_t bytes)
{
    if (charge_id_ == 0xFF || role_ != Role::Host)
        return;
    for (auto& p : peers_)
        if (p->accepted && p->id == charge_id_) {
            if (p->relay_started)
                p->relay_tokens -= (double)bytes;
            p->win_relay += bytes;
            return;
        }
}

bool Session::kick(uint8_t id, const std::string& text)
{
    if (role_ != Role::Host || id == my_id_)
        return false;
    for (auto& p : peers_)
        if (p->accepted && !p->bye && p->id == id) {
            p->drop_asked = true; // the next update() (never inside the delivery of its own packet, BUG-0029)
            p->drop_text = text.empty() ? "kicked" : text;
            return true;
        }
    return false;
}

// BUG-1108: the guest is told why (REJECT, unreliable and sent now, three times: its Connection goes with drop_peer, a
// queued reliable REJECT would never leave). A guest of any 0.7.x shows "rejected: <text>" and ends its session
void Session::drop_told(size_t idx, const std::string& text, uint8_t reason)
{
    auto& p = peers_[idx];
    Reject rej;
    rej.reason = REJ_KICKED;
    rej.text = text;
    Writer w;
    rej.write(w);
    uint32_t now = this->now();
    std::vector<uint8_t> pkt;
    for (int i = 0; i < 3; i++) {
        p->conn.send_unreliable(MSG_REJECT, w, true);
        if (p->conn.build_packet(now + 1000, pkt))
            tr_->send_to(p->conn.remote, pkt.data(), pkt.size());
    }
    drop_peer(idx, reason);
}

// BUG-1108, host, every update: the drops asked for, the limits (normal play stays far below them) and the peaks
void Session::limits(uint32_t now)
{
    auto peak = [&](uint64_t v, uint64_t& logged, const char* what, uint8_t id) {
        if (v >= 64 * 1024 && v >= logged * 2) { // a new peak (doubling steps): one line each, for the measurements
            logged = v;
            logf(cb, "net limits: new peak %s %llu bytes (player %u)", what, (unsigned long long)v, id);
        }
    };
    for (size_t i = 0; i < peers_.size();) {
        Peer& p = *peers_[i];
        if (!p.accepted || p.bye) {
            i++;
            continue;
        }
        // the 1 s windows of what this guest made the host queue and what it sent
        uint64_t in = p.conn.stats.rel_bytes_in;
        p.win_in += in - p.in_seen;
        p.in_seen = in;
        if (now - p.win_t >= 1000) {
            lim_.relay_peak = std::max(lim_.relay_peak, p.win_relay);
            lim_.in_peak = std::max(lim_.in_peak, p.win_in);
            peak(p.win_relay, relay_logged_, "queued for the players because of one guest in 1 s:", p.id);
            peak(p.win_in, in_logged_, "received from one guest in 1 s:", p.id);
            p.win_relay = p.win_in = 0;
            p.win_t = now;
        }
        size_t q = p.conn.pending_bytes();
        if (q > lim_.queue_peak) {
            lim_.queue_peak = q;
            peak(q, queue_logged_, "reliable backlog of one guest:", p.id);
        }
        // the budget: refilled at relay_rate up to relay_burst
        if (!p.relay_started) {
            p.relay_started = true;
            p.relay_tokens = relay_burst;
            p.relay_t = now;
        } else {
            int32_t dt = (int32_t)(now - p.relay_t);
            if (dt > 0) {
                p.relay_tokens = std::min<double>(relay_burst, p.relay_tokens + (double)relay_rate * dt / 1000.0);
                p.relay_t = now;
            }
        }
        std::string text;
        if (p.conn.legacy_exhausted()) {
            text = "legacy packet sequence limit reached, reconnect to continue";
            logf(cb, "player %u dropped: %s", p.id, text.c_str());
        } else if (p.drop_asked) {
            lim_.kicks++;
            logf(cb, "player %u (%s) removed by the host", p.id, p.name.c_str());
            text = p.drop_text.empty() ? "kicked" : p.drop_text;
        } else if (g_fix.queue_cap && (q > queue_cap || p.conn.stats.rel_overflow > 0)) {
            lim_.queue_drops++;
            logf(cb, "player %u (%s) dropped: %zu bytes wait for it (limit %zu, overflow %u)", p.id, p.name.c_str(), q,
                 queue_cap, p.conn.stats.rel_overflow);
            text = "the host closed the connection: too much data was waiting for this game";
        } else if (g_fix.relay_budget && p.relay_tokens < 0) {
            lim_.relay_drops++;
            logf(cb, "player %u (%s) dropped: its messages went over the session's data budget", p.id, p.name.c_str());
            text = "the host closed the connection: this game sent more data than the session allows";
        }
        if (text.empty()) {
            i++;
            continue;
        }
        const uint32_t g0 = gen_;
        drop_told(i, text); // the peer is gone: the same index is the next one
        if (role_ != Role::Host || gen_ != g0)
            return; // a leave callback ended the session
    }
}

bool Session::send_unreliable_to(uint8_t id, uint8_t type, const Writer& w)
{
    for (auto& p : peers_)
        if ((p->accepted || role_ == Role::Client) && p->id == id) {
            p->conn.send_unreliable(type, w);
            return true;
        }
    return false;
}

size_t Session::pending_to(uint8_t id) const
{
    for (auto& p : peers_)
        if (p->id == id)
            return p->conn.pending_reliable();
    return 0;
}

Connection* Session::conn_to(uint8_t id)
{
    for (auto& p : peers_)
        if (p->id == id && (p->accepted || role_ == Role::Client))
            return &p->conn;
    return nullptr;
}

uint32_t Session::peer_pose_ms(uint8_t id) const
{
    return id < kMaxPlayers ? pose_ms_[id].value_or(0) : 0;
}

uint32_t Session::pose_generation(uint8_t link, uint8_t id) const
{
    for (const auto& p : peers_)
        if (p->accepted && p->id == link && id < kMaxPlayers)
            return p->pose_generation[id];
    return 0;
}

void Session::note_pose(const PlayerState& st)
{
    if (st.id >= kMaxPlayers)
        return;
    auto& latest = pose_ms_[st.id];
    if (!latest || int32_t(st.time_ms - *latest) > 0)
        latest = st.time_ms;
}

void Session::send_state(PlayerState st)
{
    if (!connected())
        return;
    st.id = my_id_;
    st.time_ms = now();
    Writer w;
    st.write(w);
    for (auto& p : peers_)
        if (p->accepted || role_ == Role::Client) {
            if (role_ == Role::Host && p->welcome_pending) {
                if (p->conn.rel_acked(p->welcome_lo, p->welcome_hi)) {
                    p->welcome_pending = false;
                    p->has_init_pose = false;
                    p->init_pose.clear();
                } else {
                    p->init_pose = w.data;
                    p->has_init_pose = true;
                    continue;
                }
            }
            p->conn.send_unreliable(MSG_PLAYER_STATE, w, true);
        }
}

// BUG-0219: a peer that cannot join pieces gets a chat line that fits one packet (cut between two
// characters) instead of pieces it would read as broken messages, or nothing
void Session::send_chat_to(Peer& p, const Chat& c)
{
    Writer w;
    c.write(w);
    if (w.size() > Connection::kMaxSingle && g_fix.big_reliable && g_fix.peer_caps && !p.conn.peer_split) {
        Chat cut = c;
        cut.text.resize(utf8::cut_bytes(c.text, Connection::kMaxSingle - 3)); // u8 id + u16 length
        Writer wc;
        cut.write(wc);
        p.conn.send_reliable(MSG_CHAT, wc);
        charge(wc.size());
        return;
    }
    p.conn.send_reliable(MSG_CHAT, w);
    charge(w.size());
}

void Session::send_chat(const std::string& text)
{
    if (!connected())
        return;
    Chat c;
    c.id = my_id_;
    c.text = text;
    for (auto& p : peers_)
        if (p->accepted || role_ == Role::Client)
            send_chat_to(*p, c);
    if (cb.chat)
        cb.chat(my_id_, text);
}

void Session::drop_peer(size_t idx, uint8_t reason)
{
    auto& p = peers_[idx];
    bool was = p->accepted;
    uint8_t id = p->id;
    if (was && role_ == Role::Host) { // BUG-1001: when this name dropped (a player without a token may come back by it)
        uint32_t t = now();
        auto it = std::find_if(dropped_names_.begin(), dropped_names_.end(), [&](auto& e) { return e.first == p->hello_name; });
        if (it != dropped_names_.end())
            it->second = t;
        else if (dropped_names_.size() < 64)
            dropped_names_.push_back({p->hello_name, t});
    }
    logf(cb, "player %u (%s) disconnected (reason %u)", id, p->name.c_str(), reason);
    retired_.push_back(p->conn.conn_id);
    if (retired_.size() > 64)
        retired_.erase(retired_.begin());
    peers_.erase(peers_.begin() + idx);
    if (was) {
        pose_ms_[id].reset();
        for (auto& other : peers_)
            if (other->accepted)
                ++other->pose_generation[id];
        PlayerLeave pl{id, reason};
        Writer w;
        pl.write(w);
        broadcast_reliable(MSG_PLAYER_LEAVE, w);
        if (cb.player_leave)
            cb.player_leave(id, reason);
    }
}

// BUG-0774: a roster entry from the host: one clean line, never empty (the name goes into logs, the co-op
// window, the feed and the marker file of the co-op save slot)
static void clean_info(PlayerInfo& pl)
{
    pl.name = utf8::net_name(pl.name);
    if (pl.name.empty())
        pl.name = pl.id == 0 ? std::string("host") : "guest" + std::to_string(pl.id);
    pl.version = utf8::clean_text(pl.version, kVersionMax);
}

// BUG-1001 (the owner's rule, plan 0.7.14 decision 7): may this HELLO come back while the host takes no new players?
// With the token rule on and a token in the HELLO: only by that token (admitted before in this session, no live entry
// has it now). Without a token (an older SporeCoop, or the token rule off): by its name, only when nobody of that name
// is in the session now and the name dropped within kRejoinNameMs. Two friends both called "Player" are two players
bool Session::rejoin_known(const Peer& p, const Hello& h, bool by_token) const
{
    auto live = [&](auto&& same) {
        for (auto& o : peers_)
            if (o.get() != &p && o->accepted && !o->bye && same(*o))
                return true;
        return false;
    };
    if (by_token && h.has_token)
        return std::find(seen_tokens_.begin(), seen_tokens_.end(), h.token) != seen_tokens_.end() &&
               !live([&](const Peer& o) { return o.has_token && o.token == h.token; });
    auto it = std::find_if(dropped_names_.begin(), dropped_names_.end(), [&](auto& e) { return e.first == h.name; });
    return it != dropped_names_.end() && this->now() - it->second <= kRejoinNameMs &&
           !live([&](const Peer& o) { return o.hello_name == h.name; });
}

// BUG-1750: reject NaN/Inf wire floats in MSG_PLAYER_STATE before delivering or relaying
static bool player_state_finite(const PlayerState& st)
{
    return std::isfinite(st.pos.x) && std::isfinite(st.pos.y) && std::isfinite(st.pos.z) &&
           std::isfinite(st.rot.x) && std::isfinite(st.rot.y) && std::isfinite(st.rot.z) && std::isfinite(st.rot.w) &&
           std::isfinite(st.vel.x) && std::isfinite(st.vel.y) && std::isfinite(st.vel.z) &&
           std::isfinite(st.health) && std::isfinite(st.max_health) &&
           std::isfinite(st.scale) && std::isfinite(st.agl) && std::isfinite(st.body);
}

void Session::handle_msg(Peer& p, uint8_t type, Reader& r)
{
    const uint32_t g0 = gen_;
    // BUG-0861 / BUG-1742: a callback started a new session or deferred leave(): nothing more of this message
    auto restarted = [&] { return leave_pending_ || (g_fix.restart_gen && gen_ != g0); };
    if (role_ == Role::Host) {
        // BUG-1108: what the host sends while it handles a joined guest's message is charged to that guest
        struct Charge {
            uint8_t& slot;
            uint8_t was;
            ~Charge() { slot = was; }
        } charge_scope{charge_id_, charge_id_};
        if (p.accepted)
            charge_id_ = p.id;
        if (type == MSG_HELLO) {
            if (p.accepted)
                return;
            Hello h;
            if (!h.read(r))
                return;
            if (g_fix.name_clean) { // BUG-0774: before the name rules below (seen, rejoin, unique) compare it
                h.name = utf8::net_name(h.name);
                h.version = utf8::clean_text(h.version, kVersionMax);
            }
            Reject rej;
            // BUG-1281: a Lineages fork guest is refused first, before its token can replace an entry or anything
            // else of its HELLO counts (its caps bit 8 is not our family list, its later messages mean other things)
            if (g_fix.refuse_fork && compat::is_fork(h.version, h.caps, h.has_families)) {
                rej.reason = REJ_VERSION; // every 0.7.x (the fork too) shows the text
                rej.text = compat::fork_refuse_text(my_name_, version, h.version, false);
                compat_refused_++;
                fork_refused_++;
                if (cb.compat)
                    cb.compat(0xFF, compat::fork_not_let_in_text(h.name.empty() ? "a player" : h.name, h.version), true);
                Writer w;
                rej.write(w);
                p.conn.send_reliable(MSG_REJECT, w);
                logf(cb, "rejected %s: %s", p.conn.remote.masked().c_str(), rej.text.c_str());
                return;
            }
            // BUG-0867: validate connection-bound join proof before dropping any existing peer or admitting the guest
            if (g_fix.session_password && !password.empty()) {
                const std::string expect = join_proof(p.conn.conn_id, password);
                if (!h.has_join_proof || !proof_equal(h.join_proof, expect)) {
                    rej.reason = REJ_VERSION; // older clients display the message text
                    rej.text = kBadPasswordText;
                    Writer w;
                    rej.write(w);
                    p.conn.send_reliable(MSG_REJECT, w);
                    logf(cb, "rejected %s: %s", p.conn.remote.masked().c_str(), rej.text.c_str());
                    return;
                }
            }
            // BUG-0235 / BUG-1743: validate wire-family and mod compatibility BEFORE dropping a live peer by token
            const bool by_token = unique_names && rejoin_by_name && g_fix.rejoin_token;
            const compat::Conflict fam_conflict = compat::conflict(families, h.families, h.has_families, mode);
            const bool compat_ok = !(g_fix.family_check && fam_conflict.any);
            std::string mod_rej_text;
            const bool mods_ok = !mod_handshake_check ||
                                 mod_handshake_check(h.name.empty() ? "a player" : h.name, h.has_mods, h.mods,
                                                     mod_rej_text);
            bool dropped_by_token = false;
            if (by_token && h.has_token && h.proto == kProtoVersion && !(build && h.build && h.build != build) &&
                compat_ok && mods_ok)
                for (size_t k = 0; k < peers_.size(); k++) {
                    Peer* o = peers_[k].get();
                    if (o != &p && o->accepted && !o->bye && o->has_token && o->token == h.token &&
                        this->now() - o->conn.last_recv_ms > 2000) {
                        logf(cb, "player %u (%s) rejoins: its old entry is dropped", o->id, o->name.c_str());
                        drop_peer(k, 0); // PLAYER_LEAVE(old) goes out before PLAYER_JOIN(new)
                        dropped_by_token = true;
                        break;
                    }
                }
            if (restarted())
                return;
            if (h.proto != kProtoVersion) {
                rej.reason = REJ_VERSION;
                rej.text = "protocol version mismatch";
            } else if (build && h.build && h.build != build) {
                rej.reason = REJ_BUILD;
                rej.text = "different SporeApp.exe build";
            } else if (!compat_ok) {
                const compat::Conflict& c = fam_conflict;
                // B6 (BUG-1137): another revision of a message family the host's stage uses. REJ_VERSION: every 0.7.x
                // guest shows the text
                rej.reason = REJ_VERSION;
                rej.text = compat::refuse_text(my_name_, version, h.version, c.family, c.mine, c.theirs);
                compat_refused_++;
                if (cb.compat)
                    cb.compat(0xFF, compat::not_let_in_text(h.name.empty() ? "a player" : h.name, h.version, version, c.family,
                                                            c.theirs, c.mine), true);
            } else if (!mods_ok) {
                rej.reason = REJ_VERSION;
                rej.text = mod_rej_text.empty() ? "mod mismatch (strict host policy)" : mod_rej_text;
                compat_refused_++;
                if (cb.compat)
                    cb.compat(0xFF, (h.name.empty() ? std::string("a player") : h.name) + " was not let in: " + rej.text,
                              true);
            } else if (alloc_id() == 0xFF) {
                rej.reason = REJ_FULL;
                rej.text = "session is full";
            } else if (g_fix.join_seen) {
                // F3 (BUG-0768): the host's player limit and the late-join rule. BUG-1001: a rejoin is the old entry
                // dropped by its token above, or rejoin_known (its token, or without one a name dropped recently that
                // nobody has now); a name alone never passes. Every live entry counts, except a silent one of this name
                // that the name rule below (net.rejoin_token off) retires now
                bool seen = dropped_by_token || rejoin_known(p, h, by_token);
                const bool name_rule = unique_names && rejoin_by_name && !by_token;
                const std::string pname = h.name.empty() ? "guest" + std::to_string(alloc_id()) : h.name;
                int here = 1; // the host
                for (auto& o : peers_)
                    if (o.get() != &p && o->accepted && !o->bye &&
                        !(name_rule && o->name == pname && this->now() - o->conn.last_recv_ms > 2000))
                        here++;
                if (here >= max_players) {
                    rej.reason = REJ_FULL;
                    rej.text = "session is full (the host takes " + std::to_string(max_players) + " players)";
                } else if (!seen && join_closed && join_closed()) {
                    rej.reason = REJ_STARTED;
                    rej.text = "the host does not take new players after the start";
                }
            } else {
                // the rule before BUG-1001: a name seen in this session passes, and its silent entry is not counted
                bool seen = dropped_by_token ||
                            std::find(seen_names_.begin(), seen_names_.end(), h.name) != seen_names_.end();
                int here = 1; // the host
                for (auto& o : peers_)
                    if (o.get() != &p && o->accepted && !o->bye &&
                        !(seen && o->name == h.name && this->now() - o->conn.last_recv_ms > 2000))
                        here++;
                if (here >= max_players) {
                    rej.reason = REJ_FULL;
                    rej.text = "session is full (the host takes " + std::to_string(max_players) + " players)";
                } else if (!seen && join_closed && join_closed()) {
                    rej.reason = REJ_STARTED;
                    rej.text = "the host does not take new players after the start";
                }
            }
            if (rej.reason) {
                Writer w;
                rej.write(w);
                p.conn.send_reliable(MSG_REJECT, w);
                logf(cb, "rejected %s: %s", p.conn.remote.masked().c_str(), rej.text.c_str());
                return;
            }
            p.id = alloc_id();
            p.name = h.name.empty() ? "guest" + std::to_string(p.id) : h.name;
            if (unique_names) {
                // a player who rejoins after its game died (no BYE) still has its old entry until
                // that times out: an entry of this name silent for 2 s is that player, it goes now
                // and the name stays (BUG-0209)
                if (rejoin_by_name && !by_token) // the 0.7.3.0 rule: name and 2 s of silence
                    for (auto& o : peers_)
                        if (o->accepted && o.get() != &p && !o->bye && o->name == p.name &&
                            this->now() - o->conn.last_recv_ms > 2000) {
                            o->bye = true;
                            logf(cb, "player %u (%s) rejoins: its old entry is dropped", o->id, o->name.c_str());
                        }
                p.assign_unique_name([&](const std::string& n, bool storage) {
                    if (n == my_name_)
                        return true;
                    for (auto& o : peers_)
                        if (o->accepted && o.get() != &p && !o->bye &&
                            (storage && !o->store_name.empty() ? o->store_name : o->name) == n)
                            return true;
                    return false;
                });
            }
            p.accepted = true;
            // BUG-1742: arm relay token bucket immediately so same-frame burst datagrams cannot bypass net.relay_budget
            p.relay_started = true;
            p.relay_tokens = relay_burst;
            p.relay_t = last_poll_ms_ ? last_poll_ms_ : this->now();
            if (std::find(seen_names_.begin(), seen_names_.end(), p.name) == seen_names_.end())
                seen_names_.push_back(p.name);
            p.caps = h.caps;
            p.has_token = h.has_token;
            p.token = h.token;
            p.has_resume_receipt = h.has_resume_receipt;
            p.resume_receipt = h.resume_receipt;
            p.hello_name = h.name;
            if (h.has_token && std::find(seen_tokens_.begin(), seen_tokens_.end(), h.token) == seen_tokens_.end()) {
                if (seen_tokens_.size() >= 64)
                    seen_tokens_.erase(seen_tokens_.begin());
                seen_tokens_.push_back(h.token);
            }
            p.conn.peer_split = (h.caps & CAP_SPLIT) != 0;
            p.version = h.version;
            p.has_families = h.has_families;
            p.families = h.families;
            p.has_mods = h.has_mods;
            p.mods = h.mods;
            Welcome wl;
            wl.your_id = p.id;
            wl.world = world;
            wl.players = players();
            wl.ext = send_caps;
            p.conn.peer_seq32 = send_caps && (h.caps & CAP_SEQ32);
            p.conn.seq32_pending = p.conn.peer_seq32;
            if (!p.conn.peer_seq32)
                wl.caps &= ~(uint32_t)CAP_SEQ32;
            wl.host_version = version;
            wl.families = families;
            if (!send_families)
                wl.caps &= ~(uint32_t)CAP_FAMILIES;
            if (send_caps && send_mods && mods_digest) {
                wl.has_mods = true;
                wl.mods = mods_digest();
            }
            Writer w;
            wl.write(w);
            if (test_welcome) // test seam (BUG-1281): another program's WELCOME bytes
                w.data = test_welcome(p.id);
            p.welcome_lo = p.conn.next_rel_id();
            p.conn.send_reliable(MSG_WELCOME, w);
            p.welcome_hi = p.conn.next_rel_id();
            p.welcome_pending = (p.welcome_lo != p.welcome_hi);
            p.has_init_pose = false;
            p.init_pose.clear();
            PlayerJoin pj;
            pj.p = {p.id, p.name, p.version};
            Writer wj;
            pj.write(wj);
            broadcast_reliable(MSG_PLAYER_JOIN, wj, p.id);
            logf(cb, "player %u '%s' joined from %s: %s", p.id, p.name.c_str(), p.conn.remote.masked().c_str(),
                 p.version.empty() ? "version unknown (pre-0.7.4)" : p.version.c_str());
            if (cb.player_join)
                cb.player_join(pj.p);
            if (restarted())
                return;
            if (!h.caps) {
                logf(cb, "player %u '%s' uses an older SporeCoop (no HELLO caps)", p.id, p.name.c_str());
                if (cb.old_peer)
                    cb.old_peer(p.id, p.name);
            }
            return;
        }
        if (!p.accepted)
            return;
        if (dir_gate_drops(type, g_fix.dir_gate)) { // BUG-1136: a type only the host sends, from a guest
            dir_drops_++;
            if (dir_drops_ <= 5 || dir_drops_ % 100 == 0)
                logf(cb, "player %u sent %s (%u), which only the host sends: dropped (%u so far)", p.id, msg_name(type), type,
                     dir_drops_);
            return;
        }
        switch (type) {
        case MSG_PLAYER_STATE: {
            PlayerState st;
            if (!st.read(r) || !player_state_finite(st))
                return;
            st.id = p.id; // never trust the id from the wire
            note_pose(st);
            if (cb.player_state)
                cb.player_state(st);
            if (restarted())
                return;
            Writer w;
            st.write(w);
            // Only a link that saw this slot vacated needs a discriminator.
            // Old readers ignore the suffix. Never relay one supplied by a guest.
            const size_t base = w.size();
            for (auto& o : peers_)
                if (o->accepted && o->id != p.id) {
                    w.data.resize(base);
                    if (o->conn.peer_seq32 && o->pose_generation[p.id])
                        w.u32(o->pose_generation[p.id]);
                    o->conn.send_unreliable(MSG_PLAYER_STATE, w);
                }
            break;
        }
        case MSG_CHAT: {
            Chat c;
            if (!c.read(r))
                return;
            if (c.text.size() > 4000)
                c.text.resize(utf8::cut_bytes(c.text, 4000));
            c.text = utf8::clean_text(c.text, 2000);
            if (c.text.empty())
                return;
            c.id = p.id;
            if (cb.chat)
                cb.chat(c.id, c.text);
            if (restarted())
                return;
            for (auto& o : peers_)
                if (o->accepted && o->id != p.id)
                    send_chat_to(*o, c);
            break;
        }
        case MSG_PING: {
            Writer w;
            w.u32(r.u32());
            p.conn.send_unreliable(MSG_PONG, w);
            break;
        }
        case MSG_BYE:
            p.bye = true; // dropped in update()
            break;
        case MSG_ANIM: {
            AnimEvent ev;
            if (!ev.read(r))
                return;
            ev.id = p.id;
            Writer w;
            ev.write(w);
            broadcast_reliable(MSG_ANIM, w, p.id);
            Reader rr(w.data.data(), w.size());
            if (cb.custom)
                cb.custom(type, p.id, rr);
            break;
        }
        default:
            if (cb.custom)
                cb.custom(type, p.id, r);
        }
        return;
    }

    // ---- client ----
    // BUG-1801 (CORE-05): reject any reordered or spoofed host message until MSG_WELCOME completes handshake
    if (!welcomed_ && type != MSG_WELCOME && type != MSG_REJECT)
        return;
    switch (type) {
    case MSG_WELCOME: {
        // BUG-1743: ignore duplicate MSG_WELCOME once already welcomed
        if (welcomed_)
            return;
        Welcome wl;
        if (!wl.read(r))
            return;
        if (wl.your_id == 0 || wl.your_id >= kMaxPlayers) {
            logf(cb, "rejected: host assigned invalid player id %u", wl.your_id);
            if (!leave_pending_)
                pending_disc_ = "rejected: invalid player id from host";
            leave("invalid welcome");
            return;
        }
        if (g_fix.name_clean) // BUG-0774 (again below: the conflict text names the host's version)
            wl.host_version = utf8::clean_text(wl.host_version, kVersionMax);
        // BUG-1281: a host running the Lineages fork: leave before anything of it is used (nothing after its WELCOME is
        // delivered once the leave is pending)
        if (g_fix.refuse_fork && compat::is_fork(wl.host_version, wl.caps, wl.has_families)) {
            std::string host_name = "the host";
            for (auto& pl : wl.players)
                if (pl.id == 0 && !pl.name.empty())
                    host_name = utf8::net_name(pl.name);
            std::string why = "rejected: " + compat::fork_refuse_text(host_name, wl.host_version, version, true);
            logf(cb, "%s", why.c_str());
            compat_refused_++;
            fork_refused_++;
            if (!leave_pending_)
                pending_disc_ = why;
            leave("rejected");
            return;
        }
        // B6 (BUG-1137): the families every stage uses now (the host's stage is known with its first state, below)
        if (compat::Conflict c = compat::conflict(families, wl.families, wl.has_families, 0); g_fix.family_check && c.any) {
            std::string host_name = "the host";
            for (auto& pl : wl.players)
                if (pl.id == 0 && !pl.name.empty())
                    host_name = utf8::net_name(pl.name);
            std::string why = "rejected: " + compat::refuse_text(host_name, wl.host_version, version, c.family, c.theirs, c.mine);
            logf(cb, "%s", why.c_str());
            compat_refused_++;
            if (!leave_pending_)
                pending_disc_ = why;
            leave("rejected");
            return;
        }
        p.has_families = wl.has_families;
        p.families = wl.families;
        p.has_mods = wl.has_mods;
        p.mods = wl.mods;
        my_id_ = wl.your_id;
        welcome_world_ = wl.world; // BUG-0231: the host's world before its first state
        welcomed_ = true;
        p.accepted = true;
        p.conn.ack_now(); // BUG-2130: promptly ACK WELCOME so host can release held initial pose
        p.caps = wl.caps;
        p.conn.peer_seq32 = p.conn.seq32_pending && (wl.caps & CAP_SEQ32);
        p.conn.seq32_pending = false;
        p.conn.peer_split = (wl.caps & CAP_SPLIT) != 0;
        if (g_fix.name_clean) { // BUG-0774
            wl.host_version = utf8::clean_text(wl.host_version, kVersionMax);
            for (auto& pl : wl.players)
                clean_info(pl);
        }
        p.version = wl.host_version;
        roster_.clear();
        pose_ms_ = {};
        for (auto& pl : wl.players) {
            if (pl.id >= kMaxPlayers)
                continue;
            auto it = std::find_if(roster_.begin(), roster_.end(),
                                   [&](const PlayerInfo& x) { return x.id == pl.id; });
            if (it != roster_.end())
                *it = pl;
            else if (roster_.size() < (size_t)kMaxPlayers)
                roster_.push_back(pl);
        }
        for (auto& pl : roster_) {
            if (pl.id == 0)
                p.name = pl.name;
            if (pl.id == my_id_ && unique_names && !pl.name.empty())
                my_name_ = pl.name; // the host may have made it unique (BUG-0141)
        }
        logf(cb, "joined as player %u (host '%s', %d players)", my_id_, p.name.c_str(), (int)roster_.size());
        for (auto& pl : roster_)
            if (pl.id != my_id_)
                logf(cb, "player %u '%s': %s", pl.id, pl.name.c_str(),
                     pl.version.empty() ? "version unknown (pre-0.7.4)" : pl.version.c_str());
        if (cb.connected)
            cb.connected();
        if (restarted())
            return;
        in_welcome_ = true;
        for (size_t k = 0; k < roster_.size(); k++) { // by index: a callback may change the roster
            PlayerInfo pl = roster_[k];
            if (pl.id != my_id_ && cb.player_join)
                cb.player_join(pl);
            if (restarted()) {
                in_welcome_ = false;
                return;
            }
        }
        in_welcome_ = false;
        if (!wl.caps) {
            logf(cb, "the host '%s' uses an older SporeCoop (no WELCOME caps)", p.name.c_str());
            if (cb.old_peer)
                cb.old_peer(0, p.name);
        }
        break;
    }
    case MSG_REJECT: {
        Reject rej;
        rej.read(r);
        std::string why = "rejected: " + rej.text;
        logf(cb, "%s", why.c_str());
        if (!leave_pending_)
            pending_disc_ = why;
        leave("rejected"); // deferred until on_packet returns (BUG-0029)
        break;
    }
    case MSG_PLAYER_JOIN: {
        PlayerJoin pj;
        if (!pj.read(r))
            return;
        // BUG-1743: validate player id, deduplicate in-place, and bound roster_ to kMaxPlayers
        if (pj.p.id >= kMaxPlayers)
            return;
        if (g_fix.name_clean)
            clean_info(pj.p); // BUG-0774
        auto it = std::find_if(roster_.begin(), roster_.end(),
                               [&](const PlayerInfo& x) { return x.id == pj.p.id; });
        if (it != roster_.end()) {
            *it = pj.p;
            return;
        }
        if (roster_.size() >= (size_t)kMaxPlayers)
            return;
        roster_.push_back(pj.p);
        if (pj.p.id < kMaxPlayers)
            pose_ms_[pj.p.id].reset();
        logf(cb, "player %u '%s' joined: %s", pj.p.id, pj.p.name.c_str(),
             pj.p.version.empty() ? "version unknown (pre-0.7.4 or an older host)" : pj.p.version.c_str());
        if (cb.player_join)
            cb.player_join(pj.p);
        break;
    }
    case MSG_PLAYER_LEAVE: {
        PlayerLeave pl;
        if (!pl.read(r))
            return;
        auto it = std::remove_if(roster_.begin(), roster_.end(),
                                 [&](const PlayerInfo& x) { return x.id == pl.id; });
        const bool was_present = it != roster_.end();
        roster_.erase(it, roster_.end());
        if (pl.id < kMaxPlayers) {
            pose_ms_[pl.id].reset();
            // BUG-2151: on a capable host link (CAP_SEQ32), each reliable PLAYER_LEAVE for a
            // remote slot corresponds 1-to-1 with the host advancing that link's pose_generation.
            if (was_present && p.conn.peer_seq32 && g_fix.state_roster && pl.id && pl.id != my_id_)
                ++p.pose_generation[pl.id];
        }
        if (cb.player_leave)
            cb.player_leave(pl.id, pl.reason);
        break;
    }
    case MSG_PLAYER_STATE: {
        PlayerState st;
        if (!st.read(r) || !player_state_finite(st) || st.id == my_id_ || !cb.player_state)
            break;
        // BUG-0109: the host relays a leaving guest's last state unreliably, behind the frame's
        // snapshot chunks, so it can arrive after the reliable PLAYER_LEAVE: it made a ghost
        // partner that stayed for the session (and passed its buffer to the next player of the id)
        if (g_fix.state_roster && std::none_of(roster_.begin(), roster_.end(),
                                               [&](const PlayerInfo& x) { return x.id == st.id; }))
            break;
        if (st.id == 0 && (!host_state_seen_ || st.mode != host_mode_seen_) && !host_compat(p, st.mode))
            break; // B6: left (the host's stage uses a family of another revision)
        if (st.id && st.id < kMaxPlayers) {
            const uint32_t generation = r.left() == 4 ? r.u32() : 0;
            auto& current = p.pose_generation[st.id];
            if (p.conn.peer_seq32 && g_fix.state_roster) {
                // BUG-2151: on a capable link, the expected generation is bound to reliable
                // roster transitions; reject both delayed poses of earlier occupants and
                // premature poses of an unannounced replacement.
                if (generation != current)
                    break;
            } else {
                if (generation < current)
                    break; // an unreliable pose of an earlier occupant
                if (generation != current) {
                    current = generation;
                    pose_ms_[st.id].reset();
                }
            }
        }
        note_pose(st);
        cb.player_state(st);
        break;
    }
    case MSG_CHAT: {
        Chat c;
        if (!c.read(r) || c.id >= kMaxPlayers)
            break;
        if (c.text.size() > 4000)
            c.text.resize(utf8::cut_bytes(c.text, 4000));
        c.text = utf8::clean_text(c.text, 2000);
        if (!c.text.empty() && cb.chat)
            cb.chat(c.id, c.text);
        break;
    }
    case MSG_BYE:
        logf(cb, "host closed the session");
        if (!leave_pending_)
            pending_disc_ = "host closed the session";
        leave("host left"); // deferred until on_packet returns (BUG-0029)
        break;
    default:
        if (cb.custom)
            cb.custom(type, 0, r);
    }
}

std::vector<FamilyRev> compat_families() { return compat::my_families(); }

// B6 (BUG-1137), guest: the host's state names a stage (its first state, or a stage change). The first one decides the
// join: a family of another revision that stage uses ends it with the text (a host of 0.7.15 or later refused such a
// guest already; this is for an older host, which sends no revisions); a later change only warns, once per family.
// false: the session ends
bool Session::host_compat(Peer& p, uint32_t host_mode)
{
    const bool first = !host_state_seen_;
    host_state_seen_ = true;
    host_mode_seen_ = host_mode;
    compat::Conflict c = compat::conflict(families, p.families, p.has_families, host_mode);
    if (!g_fix.family_check || !c.any)
        return true;
    if (first) {
        std::string why = "rejected: " + compat::refuse_text(p.name.empty() ? "the host" : p.name, p.version, version, c.family,
                                                             c.theirs, c.mine);
        logf(cb, "%s", why.c_str());
        compat_refused_++;
        if (!leave_pending_)
            pending_disc_ = why;
        leave("rejected");
        return false;
    }
    if (std::find(p.compat_warned.begin(), p.compat_warned.end(), c.family) == p.compat_warned.end()) {
        p.compat_warned.push_back(c.family);
        std::string t = compat::stage_warn_text(p.name.empty() ? "the host" : p.name, p.version, c);
        logf(cb, "%s", t.c_str());
        if (cb.compat)
            cb.compat(0, t, false);
    }
    return true;
}

// B6 (BUG-1137), host: its stage changed; a guest whose families of that stage differ gets a warning (both games), once
// per guest and family
void Session::stage_compat()
{
    if (role_ != Role::Host || mode == host_mode_seen_)
        return;
    host_mode_seen_ = mode;
    if (!g_fix.family_check)
        return;
    // BUG-1878: snapshot gen_ and iterate by index so a cb.compat callback that leaves or restarts
    // the session cannot invalidate peers_ and cause UAF.
    const uint64_t g0 = gen_;
    for (size_t i = 0; i < peers_.size(); i++) {
        Peer* o = peers_[i].get();
        if (!o->accepted || o->bye)
            continue;
        compat::Conflict c = compat::conflict(families, o->families, o->has_families, mode);
        if (!c.any || std::find(o->compat_warned.begin(), o->compat_warned.end(), c.family) != o->compat_warned.end())
            continue;
        o->compat_warned.push_back(c.family);
        std::string t = compat::stage_warn_text(o->name, o->version, c);
        logf(cb, "%s", t.c_str());
        const uint8_t pid = o->id;
        const uint32_t conn_id = o->conn.conn_id;
        if (cb.compat)
            cb.compat(pid, t, false);
        if (role_ != Role::Host || gen_ != g0 || leave_pending_)
            return;
        if (i >= peers_.size() || peers_[i]->id != pid || peers_[i]->conn.conn_id != conn_id || peers_[i]->bye)
            continue;
        Writer w; // the guest (any version) sees the host's line too: a notice is shown by every 0.7.x
        w.str8(compat::stage_warn_text(my_name_, version, compat::Conflict{true, c.family, c.theirs, c.mine}));
        peers_[i]->conn.send_reliable(MSG_NOTICE, w);
    }
}

void Session::handle_packet(Peer& p, const uint8_t* data, size_t n, uint32_t now)
{
    const uint32_t g0 = gen_;
    delivering_ = true;
    p.conn.on_packet(data, n, now, [&](uint8_t type, Reader& r) {
        // BUG-0861: once a callback started a new session, the rest of the old session's packet is not delivered
        if (role_ != Role::None && !leave_pending_ && (gen_ == g0 || !g_fix.restart_gen))
            handle_msg(p, type, r);
    });
    if (p.conn.seq32_pending && p.conn.peer_seq32 && p.conn.rel_acked(p.welcome_lo, p.welcome_hi))
        p.conn.seq32_pending = false;
    delivering_ = false;
    zombies_.clear(); // BUG-0861: the old session's peers (and `p` with them) go only now
    if (leave_pending_) {
        // the connection is done with the packet: now it may go
        std::string why = pending_why_, disc = pending_disc_;
        pending_why_.clear();
        pending_disc_.clear();
        leave(why.c_str());
        if (!disc.empty() && cb.disconnected)
            cb.disconnected(disc);
    }
}

void Session::flush(uint32_t now)
{
    for (auto& p : peers_) {
        if (role_ == Role::Host && p->welcome_pending && p->conn.rel_acked(p->welcome_lo, p->welcome_hi)) {
            p->welcome_pending = false;
            if (p->has_init_pose) {
                Writer w;
                w.data = std::move(p->init_pose);
                p->has_init_pose = false;
                p->init_pose.clear();
                p->conn.send_unreliable(MSG_PLAYER_STATE, w, true);
            }
        }
        // the reliable bulk (world transfer) is paced by the ack window: all of it per flush on a short
        // round trip (LAN), a third on the internet; unreliable messages are stale by the next frame,
        // so they all go out (up to 64 more packets): a cell pool snapshot is one ~900-byte chunk per
        // 14 cells and used to push the player state queued after it past the limit
        int burst = (int)p->conn.ack_window() / (p->conn.rtt_ms < 40.f ? 1 : 3);
        for (int i = 0; i < burst || (i < burst + 64 && p->conn.unreliable_queued() > 0); i++) {
            // BUG-2129: reserve packet 1 inside the normal burst after the first pose packet for
            // eligible reliable work so continuous unreliable snapshots cannot starve chat or events.
            // BUG-2130: pack reliable first while a joining peer's WELCOME has not been acknowledged.
            bool rel_first = (role_ == Role::Host && p->welcome_pending) || (i == 1 && i < burst);
            if (p->conn.legacy_exhausted() || !p->conn.build_packet(now, tx_pkt_, rel_first))
                break;
            tr_->send_to(p->conn.remote, tx_pkt_.data(), tx_pkt_.size());
        }
        p->conn.drop_unreliable();
        auto& st = p->conn.stats; // BUG-0612: an unreliable message too big for any packet, said (the first, then 1 in 100)
        if (st.unrel_too_big != st.unrel_too_big_logged && (st.unrel_too_big_logged == 0 || st.unrel_too_big % 100 == 0)) {
            logf(cb, "net: an unreliable message of type %u (%u bytes) is too big for a packet: dropped (%u so far, peer %u)",
                 st.unrel_too_big_type, st.unrel_too_big_size, st.unrel_too_big, p->id);
            st.unrel_too_big_logged = st.unrel_too_big;
        }
    }
}

// BUG-0778: does a datagram (looks_valid already) carry a HELLO that reads? Only such a datagram opens a peer
bool Session::carries_hello(const uint8_t* data, size_t n, Hello* out)
{
    Reader r(data, n);
    r.skip(packet::kHeader - 1);
    uint8_t count = r.u8();
    for (int i = 0; i < count && r.ok(); i++) {
        packet::Message msg;
        if (!msg.read(r))
            return false;
        // BUG-1743: a valid initial HELLO must be rel_id == 0 (never occupy a half-open slot with rel_id != 0)
        if (msg.type == MSG_HELLO && (msg.flags & 1) && !(msg.flags & 2) && msg.rel_id == 0) {
            Reader hr(msg.data, msg.len);
            Hello h;
            if (h.read(hr)) {
                if (out)
                    *out = h;
                return true;
            }
        }
    }
    return false;
}

// BUG-0778: room for a new peer from `from`: a half-open peer (its HELLO was refused, it is waiting for its
// REJECT to arrive) goes when its address holds kHalfOpenPerIp of them already, or when the table is full; the
// oldest first. Not retired: the same game may try again and gets its REJECT again
void Session::make_room(const Endpoint& from)
{
    int same = 0;
    size_t old_ip = SIZE_MAX, old_any = SIZE_MAX;
    for (size_t k = 0; k < peers_.size(); k++) {
        const Peer& o = *peers_[k];
        if (o.accepted)
            continue;
        if (old_any == SIZE_MAX || (int32_t)(o.conn.created_ms - peers_[old_any]->conn.created_ms) < 0)
            old_any = k;
        if (o.conn.remote.ip == from.ip) {
            same++;
            if (old_ip == SIZE_MAX || (int32_t)(o.conn.created_ms - peers_[old_ip]->conn.created_ms) < 0)
                old_ip = k;
        }
    }
    size_t k = same >= kHalfOpenPerIp ? old_ip : peers_.size() >= kMaxPeers ? old_any : SIZE_MAX;
    if (k == SIZE_MAX)
        return;
    if (halfopen_evicted_++ < 5 || halfopen_evicted_ % 100 == 0)
        logf(cb, "a half-open connection from %s makes room for a new one (%u so far)", peers_[k]->conn.remote.masked().c_str(),
             halfopen_evicted_);
    peers_.erase(peers_.begin() + k);
}

// BUG-0776: a LAN discovery query is answered from a local network only (loopback, the private and link-local
// ranges, the VPN / carrier range 100.64/10, or a subnet of this machine's own adapters: a virtual LAN such as
// Radmin VPN uses 26.x), and at most kDiscoverPerSecond times a second: an open port forwarded to the internet
// used to answer anybody (a reflector, and it told the host's name and world)
bool Session::discovery_answer(const Endpoint& from, uint32_t now)
{
    if (!local_source(from.ip, lan_broadcasts))
        return false;
    if (now - disc_window_ms_ >= 1000) {
        disc_window_ms_ = now;
        disc_in_window_ = 0;
    }
    return disc_in_window_++ < kDiscoverPerSecond;
}

void Session::update_receive()
{
    if (role_ == Role::None)
        return;
    uint32_t now = this->now();
    if (lookup_ && !poll_lookup(now))
        return;
    stage_compat(); // B6 (BUG-1137), host: a stage change into a family a guest has in another revision
    const uint32_t frame_gen = gen_;
    uint8_t buf[2048];
    for (auto& p : peers_) // BUG-0651: when this game read the socket before
        p->conn.poll_prev_ms = last_poll_ms_;
    last_poll_ms_ = now;
    for (int i = 0; i < 256; i++) {
        Endpoint from;
        int n = tr_->recv_from(from, buf, sizeof buf);
        if (n == kRecvSkipped && g_fix.recv_skip_big) { // BUG-1007: one datagram too big, the next ones are still read
            recv_skipped_++;
            continue;
        }
        if (n <= 0)
            break;
        uint32_t magic = 0;
        if (n >= 4)
            memcpy(&magic, buf, 4);
        if (n >= 6 && role_ == Role::Host && magic == kDiscoverQuery) {
            if (g_fix.lan_only_disc && !discovery_answer(from, now)) {
                disc_refused_++;
                continue;
            }
            disc_answered_++;
            DiscoverReply rep;
            rep.port = tr_->local_port();
            rep.name = my_name_;
            rep.players = (uint8_t)players().size();
            rep.max_players = (uint8_t)max_players;
            rep.info = lobby_info;
            rep.has_id = g_fix.lan_dedup;
            rep.host_id = lan_id_;
            if (g_fix.session_password && rep.has_id) { // BUG-0867: optional trailing lock flag
                rep.has_flags = true;
                rep.flags = password.empty() ? 0 : DF_PASSWORD;
            }
            Writer w;
            rep.write(w);
            tr_->send_to(from, w.data.data(), w.size());
            continue;
        }
        Peer* p = find_peer(from);
        uint32_t conn = Connection::peek_conn(buf, n);
        // BUG-0778: a datagram that does not start a connection (no HELLO in it) from an endpoint without a peer, or
        // with another connection id, makes no peer and replaces none: it used to take one of 16 slots for 10 s
        if (role_ == Role::Host && (!p || p->conn.conn_id != conn)) {
            // Existing connections validate in on_packet. A new one must pass
            // the same checks before it can evict a peer or occupy a slot.
            if (!Connection::looks_valid(buf, n) || retired(conn))
                continue; // a late packet of a connection that is gone
            if (g_fix.halfopen_cap && !carries_hello(buf, (size_t)n)) {
                halfopen_refused_++;
                continue;
            }
            if (p && p->accepted) {
                Hello nh;
                bool hello = carries_hello(buf, (size_t)n, &nh);
                if (hello && g_fix.name_clean)
                    nh.version = utf8::clean_text(nh.version, kVersionMax);
                bool pw_ok = !g_fix.session_password || password.empty() ||
                             (hello && nh.has_join_proof && proof_equal(nh.join_proof, join_proof(conn, password)));
                if (!pw_ok) { // BUG-1551: an unauthenticated HELLO with a wrong password must never evict an active peer
                    if (replace_refused_++ < 5 || replace_refused_ % 100 == 0)
                        logf(cb, "a new connection from %s rejected: wrong password (player %u stays live, %u so far)",
                             from.masked().c_str(), p->id, replace_refused_);
                    continue;
                }
                // BUG-1743: validate HELLO rel_id==0 (via carries_hello), fork, proto, build, family, and mod compat
                // BEFORE evicting an active peer on NAT endpoint replacement
                std::string mod_rej_unused;
                bool compat_ok = hello && nh.proto == kProtoVersion && !(build && nh.build && nh.build != build) &&
                                 !(g_fix.refuse_fork && compat::is_fork(nh.version, nh.caps, nh.has_families)) &&
                                 !(g_fix.family_check &&
                                   compat::conflict(families, nh.families, nh.has_families, mode).any) &&
                                 (!mod_handshake_check ||
                                  mod_handshake_check(nh.name.empty() ? "a player" : nh.name, nh.has_mods, nh.mods,
                                                      mod_rej_unused));
                if (!compat_ok) {
                    if (replace_refused_++ < 5 || replace_refused_ % 100 == 0)
                        logf(cb, "a new connection from %s rejected: incompatible HELLO (player %u stays live, %u so far)",
                             from.masked().c_str(), p->id, replace_refused_);
                    continue;
                }
                if (g_fix.replace_checked) {
                    // BUG-1003: a joined guest goes only for the same game (its rejoin token) or once its own connection
                    // has been silent for 2 s (the old game is gone); until then the new HELLO waits (it is sent again)
                    bool same = hello && nh.has_token && p->has_token && nh.token == p->token;
                    if (!same && now - p->conn.last_recv_ms <= 2000) {
                        if (replace_refused_++ < 5 || replace_refused_ % 100 == 0)
                            logf(cb, "a new connection from %s waits: player %u is live (%u so far)", from.masked().c_str(), p->id,
                                 replace_refused_);
                        continue;
                    }
                }
            }
            if (p) {
                // the same address and port with a new connection id: the guest left and joined
                // again (its goodbye got lost) through a NAT / proxy that kept the mapping; the old
                // peer goes (otherwise it swallowed the new HELLO and never timed out)
                for (size_t k = 0; k < peers_.size(); k++)
                    if (peers_[k].get() == p) {
                        logf(cb, "a new connection from %s replaces player %u", from.masked().c_str(), p->id);
                        drop_peer(k, 0);
                        break;
                    }
                if (role_ != Role::Host || gen_ != frame_gen)
                    return; // BUG-1742: cb.player_leave left or restarted the session
                p = nullptr;
            }
        }
        if (!p) {
            if (role_ != Role::Host)
                continue;
            if (g_fix.halfopen_cap)
                make_room(from);
            if (peers_.size() >= kMaxPeers)
                continue;
            auto np = std::make_unique<Peer>();
            np->conn.remote = from;
            np->conn.conn_id = conn;
            np->conn.created_ms = now;
            peers_.push_back(std::move(np));
            p = peers_.back().get();
        }
        handle_packet(*p, buf, n, now);
        if (role_ == Role::None)
            return; // left during handling
        if (g_fix.restart_gen && gen_ != frame_gen)
            return; // BUG-0861: a callback started a new session: its first update is the next frame's
        // BUG-0405: a world transfer brings hundreds of packets per frame to a guest that loads; one
        // ack at the end of the frame covers the last 128 only, the rest was sent again
        if (Peer* q = find_peer(from); q && !q->conn.legacy_exhausted() && q->conn.ack_urgent()) {
            if (q->conn.build_packet(now, tx_pkt_))
                tr_->send_to(q->conn.remote, tx_pkt_.data(), tx_pkt_.size());
        }
    }

    // timeouts
    if (role_ == Role::Client) {
        if (!peers_.empty() && peers_[0]->conn.legacy_exhausted()) {
            leave("legacy packet sequence limit");
            if (cb.disconnected)
                cb.disconnected("legacy packet sequence limit reached, reconnect to continue");
            return;
        }
        if (!welcomed_ && now - join_started_ > 10000) {
            leave("join timeout");
            if (cb.disconnected)
                cb.disconnected("no answer from host (timeout)");
            return;
        }
        if (welcomed_ && !peers_.empty() && now - peers_[0]->conn.last_recv_ms > timeout_ms) {
            leave("timeout");
            if (cb.disconnected)
                cb.disconnected("connection to host lost (timeout)");
            return;
        }
    } else if (role_ == Role::Host) {
        for (size_t i = 0; i < peers_.size();) {
            auto& p = peers_[i];
            bool dead = p->bye || (p->accepted ? now - p->conn.last_recv_ms > timeout_ms
                                               : now - p->conn.created_ms > 10000);
            if (dead && !p->bye && p->accepted && g_fix.timeout_told) {
                // BUG-1420: a guest whose game stood (an editor's load) gets the REJECT: it reads it when its game goes
                // on and ends its session at once (it may join again), not after its own timeout on a dead link
                timeouts_told_++;
                drop_told(i, kTimeoutText, 1);
                if (role_ != Role::Host || gen_ != frame_gen)
                    return; // BUG-1742: cb.player_leave left or restarted the session
            } else if (dead) {
                drop_peer(i, p->bye ? 0 : 1);
                if (role_ != Role::Host || gen_ != frame_gen)
                    return; // BUG-1742: cb.player_leave left or restarted the session
            } else
                i++;
        }
        limits(now);
        if (role_ != Role::Host || gen_ != frame_gen)
            return;
    }
}

void Session::update()
{
    update_receive();
    flush_now();
}

} // namespace net
