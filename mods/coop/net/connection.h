// One logical connection over UDP: seq/ack/ackbits, reliable-ordered + unreliable messages.
#pragma once

#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <optional>
#include <vector>

#include "buffer.h"
#include "fixes.h"
#include "udp.h"

namespace net {

inline bool seq_greater(uint16_t a, uint16_t b)
{
    return ((a > b) && (a - b <= 32768)) || ((a < b) && (b - a > 32768));
}

// which of the 128 packets before the latest one arrived: bit k = sequence latest - (k + 1)
struct AckBits {
    uint64_t lo = 0, hi = 0;
    void clear() { lo = hi = 0; }
    void shift(unsigned s) // a newer packet arrived s sequence numbers later
    {
        if (s >= 128) {
            lo = hi = 0;
        } else if (s >= 64) {
            hi = s == 64 ? lo : lo << (s - 64);
            lo = 0;
        } else if (s > 0) {
            hi = (hi << s) | (lo >> (64 - s));
            lo <<= s;
        }
    }
    void set(unsigned k) { (k < 64 ? lo : hi) |= 1ull << (k & 63); }
    bool test(unsigned k) const { return k < 128 && (((k < 64 ? lo : hi) >> (k & 63)) & 1); }
};
constexpr unsigned kAckWindow = 128;
// reliable messages the receiver buffers ahead of a missing one; the sender never sends a message
// this far past the oldest unacknowledged one, so the buffer can never overflow (it used to drop the
// message of a packet it still acknowledged: lost for good, the world transfer stalled forever)
constexpr unsigned kRelWindow = 2048;
// Sender-side tracking caps: reliable packets are tracked separately from unreliable RTT probes
// so burst transfers and frame hitches never evict unacknowledged SentPkt records.
constexpr size_t kRelSentCap = kRelWindow + 1024;
constexpr size_t kUnrelSentCap = 1024;
// Maximum send-sequence age before an unacknowledged SentPkt expires (< 32768 so 16-bit seq wrap
// can never match an ancient lost datagram against a newly sent packet and poison SRTT/RTO).
constexpr uint64_t kSentSeqMaxAge = 16384;

struct ConnStats {
    uint32_t packets_sent = 0, packets_recv = 0, resends = 0, acked = 0;
    uint32_t split = 0;     // reliable messages sent in pieces (bigger than one packet)
    uint32_t too_big = 0;   // reliable messages refused: above kMaxReliable
    uint32_t joined = 0;    // reliable messages received in pieces and joined
    uint32_t frag_lost = 0; // received pieces thrown away (a message above kMaxReliable, or a peer that never split)
    uint32_t too_big_old = 0; // reliable messages not sent: above one packet for a peer that cannot join pieces
    uint32_t rel_overflow = 0; // BUG-1742: reliable messages dropped because rel_out_ reached kMaxRelOut
    // BUG-0612 (oversize part): unreliable messages that can never fit a packet (they were dropped without a word);
    // the size and type of the last one, for the session's log line
    uint32_t unrel_too_big = 0, unrel_too_big_logged = 0;
    uint8_t unrel_too_big_type = 0;
    uint32_t unrel_too_big_size = 0;
    // support diagnostics (diag_stats.cpp): datagram bytes both ways, packets lost (an ack kLostAfter
    // to kAckWindow packets later does not have them) and the round trip
    // samples since the last take_window()
    uint64_t bytes_sent = 0, bytes_recv = 0;
    uint64_t rel_bytes_in = 0; // BUG-1108: reliable payload bytes received (pieces of a split message counted as they come)
    uint32_t lost = 0;
    float rtt_min = 0, rtt_max = 0, rtt_sum = 0;
    uint32_t rtt_n = 0;
    void take_window() { rtt_min = rtt_max = rtt_sum = 0; rtt_n = 0; }
};
constexpr unsigned kLostAfter = 32;
// largest reliable message (BUG-0034): bigger ones are split into pieces of one packet each and
// joined by the receiver; this caps what a receiver collects for one message
constexpr size_t kMaxReliable = 1u << 20;
// BUG-1742: hard ceiling on unacknowledged reliable messages in rel_out_ (strictly < 65536 - kRelWindow)
// so the 16-bit wire id can never wrap onto an unacknowledged entry in rel_out_
constexpr size_t kMaxRelOut = 32768;

class Connection {
public:
    using Deliver = std::function<void(uint8_t type, Reader& payload)>;

    Endpoint remote;
    // connection id in every packet header (protocol 6): the guest picks a new one for every join,
    // so a rejoin from the same address and port (a NAT that keeps the mapping, a proxy) is a new
    // connection and late packets of the old one are told apart instead of corrupting the new one
    uint32_t conn_id = 0;
    float rtt_ms = 100.f;
    // BUG-0651: the last kRttRing round-trip samples (ms) and their q-quantile (-1 under 16 samples). The mean
    // above follows every latency spike and both games' frame times; a low quantile is the link's own latency
    static constexpr size_t kRttRing = 128;
    float rtt_ring[kRttRing] = {};
    uint32_t rtt_ring_n = 0;
    float rtt_quantile(float q) const;
    // the time (ms) of this game's previous read of the socket (Session::update): a sample's ack came in between that
    // read and this one, so half of that wait is taken off the ring's sample (a loaded game's own frame time)
    uint32_t poll_prev_ms = 0;
    uint32_t last_recv_ms = 0;
    uint32_t created_ms = 0;
    ConnStats stats;
    // BUG-0219: the peer joins split reliable messages (its HELLO / WELCOME caps bit CAP_SPLIT). A
    // 0.7.2 peer read every piece as a whole message (long chat lost, the species table emptied).
    // false (the safe side) until the handshake says otherwise
    bool peer_split = false;
    // Negotiated in HELLO/WELCOME. Reuse the oldest 32 ACK bits for two high
    // words, keeping the packet size and maximum payload identical for both modes.
    bool seq32_pending = false; // awaiting WELCOME (guest) or its ACK (host)
    bool peer_seq32 = false;
    // Only an active world transfer spanning a full legacy packet turn risks
    // replaying an old chunk with both the same packet and reliable ids.
    // Leave the last three sequence numbers for a final session REJECT.
    static constexpr uint32_t kLegacyWorldPackets = (1u << 16) - 3;
    bool legacy_exhausted() const;
    unsigned ack_window() const { return peer_seq32 ? kAckWindow - 32 : kAckWindow; }
    // the largest reliable message that goes in one packet (no split needed)
    // (kMaxPacket 1200 - the 31-byte header - type, flags, len, rel_id; checked in connection.cpp)
    static constexpr size_t kMaxSingle = 1200 - 31 - 6;

    void send_reliable(uint8_t type, const Writer& w);
    // first: ahead of what is queued (the player state must not wait behind a big snapshot)
    void send_unreliable(uint8_t type, const Writer& w, bool first = false);
    size_t pending_reliable() const { return rel_out_.size(); }
    size_t pending_bytes() const { return rel_out_bytes_; } // BUG-1108: payload bytes of the reliable messages not acked yet
    // the rel_id the next reliable message (or its first piece) gets; with it a caller marks the
    // messages it sends: [before, after) of one send
    uint16_t next_rel_id() const { return (uint16_t)next_rel_id_; }
    // every reliable message with a rel_id in [lo, hi) was acknowledged by the peer (its transport
    // has it and delivers it in order), BUG-0542
    bool rel_acked(uint16_t lo, uint16_t hi) const
    {
        for (auto& m : rel_out_)
            if ((uint16_t)((uint16_t)m.rel_id - lo) < (uint16_t)(hi - lo))
                return false;
        return true;
    }
    // BUG-2161: monotonic reliable delivery prefix boundary across 16-bit wire rel_id wrap and fragmentation.
    // rel_prefix_acked(end) is true iff every reliable message/fragment queued before `end` (including any
    // earlier gaps) has been acknowledged, ignoring anything queued at or after `end`.
    uint64_t rel_prefix_end() const { return next_rel_id_; }
    bool rel_prefix_acked(uint64_t end) const
    {
        return rel_out_.empty() || rel_out_.front().rel_id >= end;
    }

    // Builds the next datagram if anything is due (messages, acks, keepalive).
    // reliable_first: pack eligible reliable messages ahead of unreliable ones (BUG-2129; falls back
    // to ordinary unreliable-first packing when no reliable message is due).
    bool build_packet(uint32_t now, std::vector<uint8_t>& out, bool reliable_first = false);
    // Parses a datagram, updates acks, delivers messages in order. false = invalid packet.
    bool on_packet(const uint8_t* data, size_t n, uint32_t now, const Deliver& deliver);

    // BUG-0405: so many packets arrived since our last one that the oldest of them would fall out
    // of the ack bits of the next one: acknowledge now, not at the end of the frame
    bool ack_urgent() const { return g_fix.bulk_acks && recv_since_send_ >= kAckEvery; }
    // BUG-2130: prompt ACK on the next flush (e.g. client acknowledging MSG_WELCOME immediately)
    void ack_now() { ack_immediate_ = true; }
    static constexpr unsigned kAckEvery = 48;

    static bool looks_valid(const uint8_t* data, size_t n);
    static uint32_t peek_conn(const uint8_t* data, size_t n); // conn id of a valid packet

private:
    struct OutMsg {
        uint8_t type;
        uint64_t rel_id;
        std::vector<uint8_t> payload;
        bool more = false; // a piece of a split message, more pieces follow (wire flag 2)
        uint32_t last_sent = 0;
        uint16_t last_seq = 0; // the packet it went out in last (BUG-0405)
        int sends = 0;
    };
    struct SentPkt {
        uint32_t seq;
        uint64_t seq64 = 0; // monotonic send sequence (wrap-safe expiry before 16-bit seq reuse)
        uint32_t time;
        std::vector<uint64_t> rel_ids;
        bool acked = false;
        bool lost = false; // counted in stats.lost
    };

    void ack_packet(SentPkt& p, uint32_t now);
    void prune_sent(std::deque<SentPkt>& q, size_t cap);

    // BUG-0030: the first packet is seq 1. A peer that has received nothing writes ack 0 (with no ack
    // bits); with a first packet of seq 0 that "acknowledged" it, and a lost first packet of the host
    // (the WELCOME) was never resent: the join failed after 10 s. No wire change.
    uint32_t local_seq_ = 0;
    uint64_t total_seq_ = 0;
    bool seq_started_ = false;
    uint32_t remote_seq_ = 0;
    std::optional<uint32_t> legacy_world_tx_, legacy_world_rx_; // first chunk sequence per transfer
    bool legacy_world_overflow_ = false;
    AckBits recv_bits_;
    bool have_remote_ = false;
    bool ack_pending_ = false;
    bool ack_immediate_ = false;
    uint32_t last_send_ms_ = 0;
    // BUG-0405: packets received since our last packet (its ack bits cover 128 back), and the newest
    // of our packets the peer acknowledged (a message sent before it and not acknowledged is lost)
    unsigned recv_since_send_ = 0;
    uint16_t newest_acked_seq_ = 0;
    bool any_acked_ = false;

    std::deque<SentPkt> sent_rel_;
    std::deque<SentPkt> sent_unrel_;
    // A delayed ACK for a retransmitted message can outlive a full turn of the
    // 16-bit wire id. Keep monotonic 64-bit ids in both queues until SentPkt expires.
    static_assert((kSentSeqMaxAge + 1) * 255 + kMaxRelOut + kRelWindow < UINT32_MAX);
    uint64_t next_rel_id_ = 0;
    std::deque<OutMsg> rel_out_;
    size_t rel_out_bytes_ = 0; // the payload bytes in rel_out_ (BUG-1108)
    uint16_t next_rel_expected_ = 0;
    struct InMsg {
        uint8_t type, flags;
        uint32_t seq; // unwrapped sequence of the datagram carrying this message
        std::vector<uint8_t> payload;
    };
    std::map<uint16_t, InMsg> rel_in_;
    // pieces of a split reliable message received so far (reliable delivery is in order)
    std::vector<uint8_t> frag_;
    uint8_t frag_type_ = 0;
    bool frag_on_ = false, frag_drop_ = false;
    bool deliver_reliable(uint32_t seq, uint8_t type, uint8_t flags, const uint8_t* p, size_t len, const Deliver& deliver);
    std::deque<std::pair<uint8_t, std::vector<uint8_t>>> unrel_out_;
    std::vector<std::vector<uint8_t>> unrel_pool_;
    static constexpr size_t kUnrelPoolCap = 64;
    static constexpr size_t kMaxUnrelPoolBuf = 1200;

    void recycle_unrel_buf(std::vector<uint8_t>& buf)
    {
        if (unrel_pool_.size() < kUnrelPoolCap && buf.capacity() > 0 && buf.capacity() <= kMaxUnrelPoolBuf) {
            buf.clear();
            unrel_pool_.push_back(std::move(buf));
        }
    }

public:
    // unreliable messages not sent by the end of a flush are stale by the next one
    void drop_unreliable()
    {
        for (auto& [type, buf] : unrel_out_)
            recycle_unrel_buf(buf);
        unrel_out_.clear();
    }
    size_t unreliable_queued() const { return unrel_out_.size(); }

private:
};

} // namespace net
