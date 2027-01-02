// Coop session: host (server for up to 3 guests) or client. Game-agnostic.
#pragma once

#include <algorithm>
#include <array>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "connection.h"
#include "packet.h"
#include "protocol.h"
#include "transport.h"
#include "utf8.h"

namespace net {

enum class Role { None, Host, Client };

// BUG-0204: how Session starts the thread that looks a host name up. The default is a detached
// std::thread; coop.dll sets one that keeps the DLL loaded until the thread is done (hot reload).
using SpawnFn = bool (*)(void (*fn)(void*), void* arg);
extern SpawnFn g_spawn_thread;

std::vector<FamilyRev> compat_families(); // net::compat::my_families() (session.cpp: compat.h stays out of this header)

// BUG-0867: connection-bound password proof: sha256_hex(u32_le conn_id || password bytes)
std::string join_proof(uint32_t conn_id, const std::string& password);

struct Peer {
    uint8_t id = 0xFF; // player id (host side: guest id; client side: 0 = host)
    std::string name;

    // The original host suffixed the full HELLO name. Allocate that identity
    // independently so a literal name ending in " 2" cannot inherit its row.
    std::string store_name;
    template <class Taken>
    void assign_unique_name(Taken taken)
    {
        store_name = name;
        for (int k = 2; taken(store_name, true) && k < 300; ++k)
            store_name = name + " " + std::to_string(k);
        const std::string base = name;
        for (int k = 2; taken(name, false) && k < 300; ++k) {
            const std::string suffix = " " + std::to_string(k);
            name = utf8::head(base, utf8::kNameMax - suffix.size()) + suffix;
        }
    }
    std::string name_key() const { return "n:" + (store_name.empty() ? name : store_name); }

    bool accepted = false;
    bool bye = false; // said goodbye: dropped in update()
    uint32_t caps = 0;      // its HELLO / WELCOME caps (BUG-0219); 0 = an older SporeCoop
    std::string version;    // CAP_VERSION text ("" = unknown: an older SporeCoop)
    bool has_families = false;       // B6: its HELLO / WELCOME carried CAP_FAMILIES (false: before 0.7.15)
    std::vector<FamilyRev> families; // ... and these are its revisions
    bool has_mods = false;           // Modding SDK: its HELLO / WELCOME carried CAP_MODS
    ModHandshakeDigest mods{};
    bool has_token = false; // host: its HELLO carried a rejoin token (BUG-0235)
    uint64_t token = 0;
    bool has_resume_receipt = false; // host: its HELLO carried CAP_RESUME_WORLD + receipt (BUG-0869)
    uint64_t resume_receipt = 0;
    std::string hello_name; // host: the name of its HELLO, cleaned, before " 2" / "guest<id>" (BUG-1001)
    // BUG-1108, host: what this guest's messages made the host queue for the players (a token bucket in bytes: refilled
    // at Session::relay_rate up to relay_burst), the time of its last refill, and a drop asked for (coop.kick, a limit)
    double relay_tokens = -1; // < 0 before its first refill: full
    uint32_t relay_t = 0;
    bool relay_started = false;
    uint32_t win_t = 0;                         // measuring: the 1 s window of the peaks below
    uint64_t win_relay = 0, win_in = 0, in_seen = 0;
    bool drop_asked = false;
    std::string drop_text; // what the guest is told (REJECT)
    // BUG-2130: host tracks the reliable range of MSG_WELCOME (including fragments) and holds only
    // the freshest initial pose until WELCOME is acknowledged so loss, reordering, or fragmentation
    // cannot cause the guest's pre-WELCOME receive filter (BUG-1801) to discard the first pose.
    bool welcome_pending = false;
    uint16_t welcome_lo = 0, welcome_hi = 0;
    bool has_init_pose = false;
    std::vector<uint8_t> init_pose;
    // Per link: how often a relayed player slot has been vacated since this peer joined.
    std::array<uint32_t, kMaxPlayers> pose_generation{};
    // BUG-2229: message families already warned on this connection (host: per guest peer; guest: host peer).
    std::vector<uint8_t> compat_warned;
    Connection conn;
};

class Session {
public:
    struct Callbacks {
        std::function<void(const std::string&)> log;
        std::function<void()> connected;                       // client: welcome received
        std::function<void(const std::string&)> disconnected;  // client: lost / rejected / host left
        std::function<void(const PlayerInfo&)> player_join;
        std::function<void(uint8_t id, uint8_t reason)> player_leave;
        std::function<void(const PlayerState&)> player_state;
        std::function<void(uint8_t id, const std::string& text)> chat;
        std::function<void(uint8_t type, uint8_t from, Reader& payload)> custom; // other msgs
        // a player (host: a guest; guest: the host, id 0) runs an older SporeCoop without the HELLO
        // extension: long chat lines reach them cut, messages above one packet not at all (BUG-0219)
        std::function<void(uint8_t id, const std::string& name)> old_peer;
        // B6 (BUG-1137): a line for the player about another version's message families: `refused` (host: a guest not
        // let in, id 0xFF) or a warning (a stage change into a family that differs: host: that guest's id, guest: 0)
        std::function<void(uint8_t id, const std::string& text, bool refused)> compat;
    } cb;

    uint32_t build = 0;      // exe build id; mismatch = reject
    // B6 (BUG-1137): this game's message family revisions (net/messages.def), sent in HELLO / WELCOME (CAP_FAMILIES); a
    // peer with another rev of a family the stage uses is refused (net/compat.h). Tests change it (coop.compat plant)
    std::vector<FamilyRev> families = compat_families();
    // host: its game mode (coop.cpp sets it every frame): the stage whose families a joining guest must match
    uint32_t mode = 0;
    uint32_t compat_refused() const { return compat_refused_; } // joins refused for a family conflict (either role)
    std::string version;     // ours for HELLO / WELCOME (CAP_VERSION): "coop X, SporeKit Y, <game build> <exe hash>"
    // BUG-0141: names are unique in a session (the host appends " 2", " 3" to a taken name; the
    // guest takes its name from the roster). Space tables keyed by name mixed up two players with
    // the same (default) name. false = the old behaviour (tests: coop.fix core.unique_names off)
    bool unique_names = true;
    // a new player with the name of an entry silent for 2 s replaces it (a rejoin after a crash)
    // instead of getting "name 2". false = rename (tests: coop.fix core.rejoin_name off, BUG-0209)
    bool rejoin_by_name = true;
    // BUG-0235: the rejoin token this game sends in its HELLO (0 = none). The same game after a crash
    // sends the same token (coop.dll keeps it in a file until a clean leave); the host replaces a
    // silent entry only on an equal token (net::g_fix.rejoin_token), never by the name alone
    uint64_t rejoin_token = 0;
    // BUG-0869: guest: the Cell warm reconnect receipt to carry in HELLO (CAP_RESUME_WORLD); 0 = none
    uint64_t resume_receipt = 0;
    bool send_caps = true; // not a lab switch: test seam, false = HELLO / WELCOME without the extension (0.7.2 shape)
    bool send_families = true; // not a lab switch: test seam, false = HELLO / WELCOME without CAP_FAMILIES (0.7.14 shape)
    // Modding SDK CAP_MODS handshake: opt-in (enabled by session_glue.cpp; off by default in unit net_tests)
    bool send_mods = false;
    std::function<ModHandshakeDigest()> mods_digest;
    std::function<bool(const std::string& peer_name, bool peer_has_mods, const ModHandshakeDigest& peer_mods,
                       std::string& reject_reason)> mod_handshake_check;
    // not lab switches: test seams (BUG-1281), the HELLO payload sent instead of ours / the WELCOME payload for a guest
    // id (a recorded HELLO / WELCOME of another program, the Lineages fork)
    std::vector<uint8_t> test_hello;
    std::function<std::vector<uint8_t>(uint8_t your_id)> test_welcome;
    uint32_t fork_refused() const { return fork_refused_; } // BUG-1281: Lineages fork peers refused (either role)
    // host: its world id (save CRC in Cell / Creature / Tribe / Civ, else 0), sent in WELCOME; coop.cpp
    // sets it every frame (host_world.h). Guest: welcome_world() is what the host sent (0 = unknown
    // or an older host), until leave(). The field stays where it is in Welcome (BUG-0231)
    uint32_t world = 0;
    uint32_t welcome_world() const { return welcome_world_; }
    // BUG-1691: true while cb.player_join is hydrating already-present peers from MSG_WELCOME (not a live join)
    bool in_welcome() const { return in_welcome_; }
    uint32_t timeout_ms = 30000; // the game can block for a long time while saving/loading
    // BUG-1420, host: what a guest dropped for silence is told (net.timeout_told): its game stood longer than
    // timeout_ms (an editor's load, a hang); it reads this when it goes on and ends its session, then it may join again
    static constexpr const char* kTimeoutText =
        "the host heard nothing from this game for 30 s (it stood, maybe in an editor's load) and went on without it: "
        "join again";
    uint32_t timeouts_told() const { return timeouts_told_; } // BUG-1420: guests dropped for silence and told so
    std::string lobby_info;  // host: shown to players looking for games on the network
    // BUG-0867: optional session password (host: required from joining guests; guest: hashed into CAP_JOIN_PROOF).
    // Never logged, written to ini, or printed in status / crash reports.
    std::string password;
    static constexpr const char* kBadPasswordText = "Incorrect or missing server password.";
    // F3 (BUG-0768), host: the players the session takes, the host counted (all.max_players, 2..kMaxPlayers), and
    // whether a new player is refused now (all.late_join off while the host plays its world). A player who was in
    // this session already (its name, or its rejoin token) may always come back. coop.cpp sets both every frame
    int max_players = kMaxPlayers;
    std::function<bool()> join_closed;
    // BUG-0776, host: the broadcast addresses of this machine's adapters (network byte order, coop.cpp from
    // adapters::list()): a discovery query from one of their subnets is answered too (a virtual LAN outside the
    // private ranges)
    std::vector<uint32_t> lan_broadcasts;
    static constexpr uint32_t kDiscoverPerSecond = 20; // BUG-0776: discovery answers a second, all senders together
    static constexpr size_t kMaxPeers = 16;            // host: accepted and half-open peers
    static constexpr int kHalfOpenPerIp = 4;           // BUG-0778: half-open peers of one address (a NAT: several games)
    // BUG-1001: a player without a rejoin token comes back after the start by its name only within this time of its drop
    static constexpr uint32_t kRejoinNameMs = 10 * 60 * 1000;
    // BUG-1007: what Transport::recv_from returns for one datagram it had to drop (too big for the buffer): more may follow
    static constexpr int kRecvSkipped = -2;
    // BUG-1108, host: robustness limits per guest (net.queue_cap, net.relay_budget). Normal play stays far below them
    // (docs/04-netcode.md#netcode-limits has the measured peaks); a guest over one is dropped with a log line and told
    // why. Members, not constants: the unit tests lower them
    static constexpr size_t kQueueCap = 32u << 20;     // reliable bytes waiting for one guest
    static constexpr uint32_t kRelayRate = 2u << 20;   // bytes/s the host queues for the players because of one guest
    static constexpr uint32_t kRelayBurst = 32u << 20; // ... and at most this much above that rate at once
    size_t queue_cap = kQueueCap;
    uint32_t relay_rate = kRelayRate, relay_burst = kRelayBurst;
    // host: drop guest `id` at the next update(), with a REJECT that tells it `text` (coop.kick, BUG-1108). false = no
    // such guest (the host itself, or not here)
    bool kick(uint8_t id, const std::string& text);
    // host, measuring (BUG-1108): the largest reliable backlog of one guest, the most bytes one guest's messages made the
    // host queue in 1 s, the most reliable bytes received from one guest in 1 s, and the guests dropped by each limit
    struct LimitStats {
        size_t queue_peak = 0;
        uint64_t relay_peak = 0, in_peak = 0;
        uint32_t queue_drops = 0, relay_drops = 0, kicks = 0;
    };
    const LimitStats& limit_stats() const { return lim_; }
    // host (BUG-1136, net.dir_gate): messages of a type only the host sends that came from a guest, dropped
    uint32_t dir_drops() const { return dir_drops_; }

    bool host(uint16_t port, const std::string& name, std::string& err);
    bool join(const std::string& addr, const std::string& name, std::string& err);
    void leave(const char* why = "left");
    void update();         // call outside split frame loop: receive, timeouts, send
    void update_receive(); // frame receive phase only (receive, urgent acks, timeouts, limits; call flush_now() after queuing state)
    // BUG-1419: what is queued goes out now (no receive, no timeouts): a message told just before the game's main
    // thread stands for long (host_busy_long_wait), or end-of-frame send flush after frame_send_state
    void flush_now()
    {
        if (role_ != Role::None)
            flush(now());
    }

    void send_state(PlayerState st);              // own state
    void send_chat(const std::string& text);
    void broadcast_reliable(uint8_t type, const Writer& w, int except_id = -1);
    bool send_reliable_to(uint8_t id, uint8_t type, const Writer& w); // host: guest id, client: 0
    // player event (reliable): client -> host, host relays to the other guests
    void send_event(uint8_t type, const Writer& w);
    size_t pending_to(uint8_t id) const;
    bool send_unreliable_to(uint8_t id, uint8_t type, const Writer& w);
    // the connection to a player (host: a guest, guest: the host, id 0) for the support statistics
    // (diag_stats.cpp), nullptr when there is none; valid until the next update()
    Connection* conn_to(uint8_t id);
    uint32_t peer_pose_ms(uint8_t id) const; // direct or relayed, on the sender's clock, zero before its first pose
    uint32_t pose_generation(uint8_t link, uint8_t id) const;

    Role role() const { return role_; }
    uint8_t my_id() const { return my_id_; }
    bool connected() const { return role_ == Role::Host || (role_ == Role::Client && welcomed_); }
    std::string name_of(uint8_t id) const;
    // C7 (BUG-1160), host: the message family revisions an accepted guest's HELLO listed (`has` false: it listed none,
    // a version before 0.7.15); false when there is no such guest
    bool peer_families(uint8_t id, bool& has, std::vector<FamilyRev>& out) const;
    // BUG-0869, host: the Cell warm reconnect receipt an accepted guest sent in its HELLO (CAP_RESUME_WORLD);
    // false when no such guest or its HELLO carried no non-zero receipt
    bool peer_resume_receipt(uint8_t id, uint64_t& receipt) const;
    // BUG-1282 / BUG-1283, guest: the message family revisions the host's WELCOME listed (`has` false: none, a version
    // before 0.7.15); false before the WELCOME and on the host (peer_families above answers only on the host)
    bool host_families(bool& has, std::vector<FamilyRev>& out) const;
    // Modding SDK: CAP_MODS handshake digest advertised by accepted guest (host) or host (client).
    bool peer_mods(uint8_t id, bool& has, ModHandshakeDigest& out) const;
    bool host_mods(bool& has, ModHandshakeDigest& out) const;
    // BUG-1107, host: a stable key of a player for state the host keeps across its rejoin (Space colonies, cargo hold,
    // badges, Rivals budget). From its rejoin token when its HELLO had one (hashed: the key is never sent or shown),
    // else from its session name (an older SporeCoop). The same game after a crash or a leave has the same key; a
    // different game under a departed player's name does not. "" = no such player. A guest knows no tokens: name.
    std::string player_key(uint8_t id) const;
    std::vector<PlayerInfo> players() const; // including self
    std::string status() const;
    uint16_t port() const { return tr_->local_port(); }
    // round trip time to a player in ms (host: any guest, guest: the host), -1 if unknown
    int rtt_of(uint8_t id) const;
    // BUG-0651: the q-quantile of the last round-trip samples to that peer (ms), -1 = none (yet)
    float rtt_quantile_of(uint8_t id, float q) const;
    // the link to a player (host: any guest, guest: the host) for the support trace: no address
    struct Link {
        int rtt_ms = -1;
        uint32_t sent = 0, resends = 0, silent_ms = 0, pending = 0;
    };
    bool link_of(uint8_t id, Link& out) const;
    // BUG-2161: per-connection reliable prefix boundary through the last queued message (bound by conn_id).
    bool rel_prefix_end(uint8_t id, uint32_t& conn_id, uint64_t& end) const;
    bool rel_prefix_status(uint8_t id, uint32_t conn_id, uint64_t end, bool& acked) const;
    std::string host_address() const; // guest: "ip:port" of the host
    bool resolving() const { return lookup_ != nullptr; } // guest: the host name is being looked up
    struct Lookup; // a name lookup on a worker thread (BUG-0204)
    static constexpr uint32_t kLookupTimeoutMs = 20000;
    size_t peer_count() const { return peers_.size(); } // host: accepted and half-open peers

    // test seam (tests/fuzz_decoders.cpp): another network and clock; nullptr = UDP and now_ms()
    void set_transport(Transport* t) { tr_ = t ? t : &udp_; }
    uint32_t (*clock)() = nullptr;

private:
    void handle_packet(Peer& p, const uint8_t* data, size_t n, uint32_t now);
    void handle_msg(Peer& p, uint8_t type, Reader& r);
    void flush(uint32_t now);
    Peer* find_peer(const Endpoint& e);
    void drop_peer(size_t idx, uint8_t reason);
    void send_chat_to(Peer& p, const Chat& c);
    uint8_t alloc_id() const;
    std::vector<std::string> seen_names_; // host: every name admitted since host() (the late-join rule before BUG-1001)
    // BUG-1001, host: the rejoin tokens admitted since host(), and when a name (Peer::hello_name) was last dropped
    std::vector<uint64_t> seen_tokens_;
    std::vector<std::pair<std::string, uint32_t>> dropped_names_;
    bool rejoin_known(const Peer& p, const Hello& h, bool by_token) const; // BUG-1001: may come back after the start
    bool retired(uint32_t conn) const;
    void start_hello(const Endpoint& ep, uint32_t now);
    void restart_leave();                  // BUG-0861: host() / join(): the old session ends now, also in a delivery
    void end_session(const char* why);     // leave() without the deferral
    static bool carries_hello(const uint8_t* data, size_t n, Hello* out = nullptr); // BUG-0778 (out: BUG-1003)
    void make_room(const Endpoint& from);  // BUG-0778
    bool discovery_answer(const Endpoint& from, uint32_t now); // BUG-0776
    bool poll_lookup(uint32_t now); // false = the session ended or still waits

    std::shared_ptr<Lookup> lookup_;
    uint16_t lookup_port_ = 0;
    uint32_t lookup_started_ = 0;

    Role role_ = Role::None;
    uint32_t now() const { return clock ? clock() : now_ms(); }
    UdpTransport udp_;
    Transport* tr_ = &udp_;
    std::string my_name_;
    uint32_t lan_id_ = 0; // BUG-0210: DiscoverReply::host_id of the game hosted now
    uint8_t my_id_ = 0;
    bool welcomed_ = false;
    bool in_welcome_ = false;
    uint32_t welcome_world_ = 0; // guest: Welcome::world of the host
    uint32_t join_started_ = 0;
    uint32_t last_poll_ms_ = 0; // BUG-0651: the previous update's socket read
    std::vector<std::unique_ptr<Peer>> peers_;
    std::vector<PlayerInfo> roster_; // client: known players (incl. host)
    std::array<std::optional<uint32_t>, kMaxPlayers> pose_ms_{};
    void note_pose(const PlayerState& st);
    std::vector<uint32_t> retired_;  // host: conn ids of dropped peers (their late packets are ignored)
    // BUG-0029: a leave() asked for while a Connection is parsing a packet (REJECT, BYE, a callback)
    // waits until on_packet has returned: leave() frees the peers and with them that Connection
    bool delivering_ = false;
    bool leave_pending_ = false;
    std::string pending_why_;  // leave() reason
    std::string pending_disc_; // cb.disconnected text after the deferred leave ("" = none)
    std::vector<uint8_t> tx_pkt_; // reusable packet build buffer across flushes
    // BUG-0861: changes with every host(), join() and end of a session; a delivery or an update that sees it change
    // stops working for the old session. zombies_: the old session's peers while their packet is still parsed
    uint32_t gen_ = 0;
    std::vector<std::unique_ptr<Peer>> zombies_;
    uint32_t disc_window_ms_ = 0, disc_in_window_ = 0, disc_answered_ = 0, disc_refused_ = 0; // BUG-0776
    uint32_t dir_drops_ = 0; // BUG-1136
    // B6 (BUG-1137): host: the stage last checked; guest: the host's stage of its last state and whether one came
    uint32_t host_mode_seen_ = 0;
    bool host_state_seen_ = false;
    uint32_t compat_refused_ = 0;
    uint32_t fork_refused_ = 0;
    bool host_compat(Peer& p, uint32_t host_mode);
    void stage_compat();
    uint32_t halfopen_refused_ = 0, halfopen_evicted_ = 0;                                      // BUG-0778
    uint32_t replace_refused_ = 0;                                                              // BUG-1003
    uint32_t timeouts_told_ = 0; // BUG-1420
    uint32_t recv_skipped_ = 0;                                                                 // BUG-1007
    // BUG-1108: the guest whose message is being handled (its id; 0xFF = none): what the host sends meanwhile is charged
    // to it. limits(): the drops and the peaks, every update
    uint8_t charge_id_ = 0xFF;
    void charge(size_t bytes);
    void limits(uint32_t now);
    void drop_told(size_t idx, const std::string& text, uint8_t reason = 0); // reason: PlayerLeave's (1 timeout)
    LimitStats lim_;
    uint64_t queue_logged_ = 0, relay_logged_ = 0, in_logged_ = 0;
};

constexpr size_t kWorldChunkBytes = 1000;

// Keep the serialized MTU check and bound the chunk span across send-window
// flushes. The live guard still covers retries and unrelated traffic.
template <class Files>
size_t world_packet_count(size_t offer_bytes, const Files& files, size_t done_bytes)
{
    size_t packets = 1, used = packet::kHeader, windowed = 0;
    auto pack = [&](size_t payload) {
        const size_t bytes = packet::kReliableHeader + payload;
        if (used + bytes > kMaxPacket) {
            ++packets;
            used = packet::kHeader;
        }
        used += bytes;
    };
    pack(offer_bytes);
    Writer chunk_header;
    WorldChunk{}.write(chunk_header);
    for (const auto& f : files) {
        Writer file;
        WorldFile{0, (uint32_t)f.data.size(), f.rel}.write(file);
        pack(file.size());
        size_t left = f.data.size();
        // world.cpp queues FILE and the first CHUNK together. If FILE spills
        // into a new packet, only an oversized pair needs a second one. If
        // FILE fits the previous packet, the chunk adds at most one packet.
        if (packet::kHeader + 2 * packet::kReliableHeader + file.size() + chunk_header.size() +
                std::min(left, kWorldChunkBytes) > kMaxPacket)
            ++windowed;
        do { // The sender emits one chunk even for an empty file.
            const size_t n = std::min(left, kWorldChunkBytes);
            ++windowed;
            pack(chunk_header.size() + n);
            left -= n;
        } while (left);
    }
    pack(done_bytes);
    // The guard starts at the first CHUNK, so OFFER adds nothing to its
    // span. DONE can need a separate packet before the last CHUNK is ACKed.
    ++windowed;
    return std::max(packets, windowed);
}

template <class Files>
bool send_world_offer(Session& s, uint8_t peer, uint32_t world_id, const std::string& planet,
                      const Files& files, const char* update_notice, size_t done_bytes = sizeof(uint32_t))
{
    auto* conn = s.conn_to(peer);
    if (!conn)
        return false;
    WorldOffer off;
    off.world_id = world_id;
    off.planet = planet;
    off.file_count = (uint16_t)files.size();
    for (const auto& f : files)
        off.total_size += (uint32_t)f.data.size();
    Writer w;
    off.write(w);
    // At equality the final CHUNK can still be awaiting its ACK when legacy_exhausted() runs.
    if (!conn->peer_seq32 && world_packet_count(w.size(), files, done_bytes) >= Connection::kLegacyWorldPackets) {
        Writer notice;
        notice.str8(update_notice);
        s.send_reliable_to(peer, MSG_NOTICE, notice);
        if (s.cb.compat)
            s.cb.compat(peer, update_notice, false);
        return false;
    }
    return s.send_reliable_to(peer, MSG_WORLD_OFFER, w);
}

} // namespace net
