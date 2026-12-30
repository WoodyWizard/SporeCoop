#include "connection.h"

#include <algorithm>
#include <cstring>

#include "fixes.h"
#include "packet.h"
#include "protocol.h"

namespace net {

bool Connection::looks_valid(const uint8_t* data, size_t n)
{
    if (n < packet::kHeader)
        return false;
    Reader r(data, n);
    if (r.u32() != kMagic || r.u16() != kProtoVersion)
        return false;
    // Preflight the complete message list before accepting ACKs, delivering a
    // prefix, or allowing a HELLO at the front to replace an existing session.
    r.skip(packet::kHeader - 6 - 1);
    uint8_t count = r.u8();
    packet::Message msg;
    for (unsigned i = 0; i < count; i++)
        if (!msg.read(r))
            return false;
    return true;
}

uint32_t Connection::peek_conn(const uint8_t* data, size_t n)
{
    uint32_t c = 0;
    if (n >= 10)
        memcpy(&c, data + 6, 4);
    return c;
}

// payload of a reliable message that fits one packet (header + type, flags, len, rel_id)
static constexpr size_t kRelPiece = kMaxPacket - packet::kHeader - packet::kReliableHeader;
static_assert(kRelPiece == Connection::kMaxSingle, "Connection::kMaxSingle is one reliable piece");

void Connection::send_reliable(uint8_t type, const Writer& w)
{
    if (g_fix.big_reliable && w.data.size() > kRelPiece) {
        // BUG-0034: a message that fits no packet was never sent and blocked every reliable message
        // after it (and the due check sent a burst of empty packets every frame): split it into
        // pieces of one packet, flag 2 on all but the last; the receiver joins them in order
        if (w.data.size() > kMaxReliable) {
            stats.too_big++;
            return;
        }
        if (g_fix.peer_caps && !peer_split) {
            // BUG-0219: an older peer would read each piece as a whole message; queuing it whole
            // brings back the BUG-0034 stall: not sent (callers cut what can be cut, e.g. chat)
            stats.too_big_old++;
            return;
        }
        size_t pieces = (w.data.size() + kRelPiece - 1) / kRelPiece;
        if (rel_out_.size() + pieces > kMaxRelOut) {
            stats.rel_overflow++;
            return;
        }
        stats.split++;
        for (size_t off = 0; off < w.data.size(); off += kRelPiece) {
            size_t n = std::min(kRelPiece, w.data.size() - off);
            OutMsg m;
            m.type = type;
            m.rel_id = next_rel_id_++;
            m.payload.assign(w.data.begin() + off, w.data.begin() + off + n);
            m.more = off + n < w.data.size();
            rel_out_bytes_ += m.payload.size();
            rel_out_.push_back(std::move(m));
        }
        return;
    }
    if (rel_out_.size() >= kMaxRelOut) {
        stats.rel_overflow++;
        return;
    }
    if (type == MSG_WORLD_OFFER)
        legacy_world_tx_.reset();
    OutMsg m;
    m.type = type;
    m.rel_id = next_rel_id_++;
    m.payload = w.data;
    rel_out_bytes_ += m.payload.size();
    rel_out_.push_back(std::move(m));
}

bool Connection::deliver_reliable(uint32_t seq, uint8_t type, uint8_t flags, const uint8_t* p, size_t len, const Deliver& deliver)
{
    // Only reliable order determines which offer a chunk belongs to. A new
    // offer after a cancelled transfer may still be in flight at packet arrival.
    if (!peer_seq32) {
        if (type == MSG_WORLD_OFFER || type == MSG_WORLD_DONE)
            legacy_world_rx_.reset();
        else if (type == MSG_WORLD_CHUNK) {
            if (!legacy_world_rx_)
                legacy_world_rx_ = seq;
            else if (seq - *legacy_world_rx_ > UINT16_MAX) {
                // A retry of the first chunk can have a later sequence than
                // the next buffered chunk. Keep the earliest packet as origin.
                if (*legacy_world_rx_ - seq > UINT16_MAX) {
                    legacy_world_overflow_ = true;
                    return false;
                }
                legacy_world_rx_ = seq;
            }
        }
    }
    stats.rel_bytes_in += len; // BUG-1108: what the peer sends, pieces counted as they come
    bool more = (flags & 2) != 0;
    if (!more && !frag_on_) {
        Reader pr(p, len);
        deliver(type, pr);
        return true;
    }
    if (!frag_on_ || frag_type_ != type) { // the first piece (a different type: the old one was cut)
        frag_.clear();
        frag_on_ = true;
        // BUG-0219: a peer that never announced splitting sends no pieces: drop, do not join
        frag_drop_ = g_fix.peer_caps && !peer_split;
        frag_type_ = type;
    }
    if (!frag_drop_ && frag_.size() + len > kMaxReliable) {
        frag_drop_ = true; // never collect more than the sender may send
        frag_.clear();
        frag_.shrink_to_fit();
    }
    if (!frag_drop_)
        frag_.insert(frag_.end(), p, p + len);
    if (more)
        return true;
    frag_on_ = false;
    if (frag_drop_) {
        stats.frag_lost++;
        return true;
    }
    stats.joined++;
    std::vector<uint8_t> whole = std::move(frag_);
    frag_.clear();
    Reader pr(whole.data(), whole.size());
    deliver(type, pr);
    return true;
}

static constexpr size_t kMsgHeader = 4; // type, flags, size

void Connection::send_unreliable(uint8_t type, const Writer& w, bool first)
{
    if (packet::kHeader + kMsgHeader + w.data.size() > kMaxPacket) { // never fits a packet: counted (BUG-0612)
        stats.unrel_too_big++;
        stats.unrel_too_big_type = type;
        stats.unrel_too_big_size = (uint32_t)w.data.size();
        return;
    }
    std::vector<uint8_t> buf;
    if (!unrel_pool_.empty()) {
        buf = std::move(unrel_pool_.back());
        unrel_pool_.pop_back();
    }
    buf.assign(w.data.begin(), w.data.end());
    if (first)
        unrel_out_.emplace_front(type, std::move(buf));
    else
        unrel_out_.emplace_back(type, std::move(buf));
}

bool Connection::legacy_exhausted() const
{
    if (peer_seq32)
        return false;
    if (legacy_world_overflow_)
        return true;
    return legacy_world_tx_ && local_seq_ - *legacy_world_tx_ >= kLegacyWorldPackets &&
           std::any_of(rel_out_.begin(), rel_out_.end(), [](const OutMsg& m) { return m.type == MSG_WORLD_CHUNK; });
}

bool Connection::build_packet(uint32_t now, std::vector<uint8_t>& out, bool reliable_first)
{
    const bool exhausted = legacy_exhausted();
    if (exhausted && (unrel_out_.empty() || (unrel_out_.front().first != MSG_REJECT && unrel_out_.front().first != MSG_BYE)))
        return false;
    // NET-10: cap RTO and silent_rto so delayed or crafted ACKs cannot stretch recovery to minutes.
    static constexpr uint32_t kMaxRtoMs = 2000u;
    static constexpr uint32_t kMaxSilentRtoMs = 5000u;
    uint32_t rto = std::min((uint32_t)std::max(100.f, rtt_ms * 1.5f + 20.f), kMaxRtoMs);
    uint64_t oldest = rel_out_.empty() ? 0 : rel_out_.front().rel_id; // rel_out_ is in rel_id order
    // BUG-0405: a guest that loads reads and acks its packets once per frame (frames of 200-950 ms):
    // every message sent in the last stall was resent at the rto although it waited in the guest's
    // socket. A message is sent again when a packet sent after it was acknowledged (it was lost) or
    // when the peer has said nothing for a long while (both lost, or a stall); the rto first in both.
    uint32_t silent_rto = std::min(std::max<uint32_t>(rto * 4, 1000u), kMaxSilentRtoMs);
    bool evidence = g_fix.bulk_acks;
    auto due = [&](const OutMsg& m) {
        if (m.rel_id - oldest >= kRelWindow)
            return false;
        if (m.sends == 0)
            return true;
        if (now - m.last_sent < rto)
            return false;
        if (!evidence)
            return true;
        return (any_acked_ && seq_greater(newest_acked_seq_, m.last_seq)) || now - m.last_sent >= silent_rto;
    };
    bool any_rel_due = false;
    for (auto& m : rel_out_) {
        if (m.rel_id - oldest >= kRelWindow)
            break;
        if (due(m)) {
            any_rel_due = true;
            break;
        }
    }
    uint32_t since = now - last_send_ms_;
    bool keepalive = since >= 250 || (ack_pending_ && since >= 30) || ack_urgent() || ack_immediate_;
    if (unrel_out_.empty() && !any_rel_due && !keepalive)
        return false;

    // Reuse caller-supplied output buffer capacity to avoid per-packet heap reallocations.
    Writer w;
    w.data.swap(out);
    w.data.clear();
    if (w.data.capacity() < kMaxPacket)
        w.data.reserve(kMaxPacket);
    w.u32(kMagic);
    w.u16(kProtoVersion);
    w.u32(conn_id);
    if (!seq_started_) {
        seq_started_ = true;
        if (g_fix.first_ack) // read at the first packet, so a test can switch it per connection
            local_seq_ = 1;
    }
    uint32_t seq = local_seq_++;
    uint64_t seq64 = ++total_seq_;
    w.u16((uint16_t)seq);
    w.u16((uint16_t)remote_seq_);
    AckBits bits = have_remote_ ? recv_bits_ : AckBits{};
    if (seq32_pending)
        bits.hi = (uint32_t)bits.hi; // safe even if reordered past WELCOME
    else if (peer_seq32)
        bits.hi = (uint32_t)bits.hi | ((uint64_t)(seq >> 16) << 32) | ((uint64_t)(remote_seq_ >> 16) << 48);
    w.raw(&bits.lo, 8);
    w.raw(&bits.hi, 8);
    size_t count_pos = w.size();
    w.u8(0);
    uint8_t count = 0;
    SentPkt sp;
    sp.seq = seq;
    sp.seq64 = seq64;
    sp.time = now;

    auto pack_unreliable = [&]() {
        // unreliable first (latest state matters most); what does not fit goes into the next packet of
        // this flush (snapshots come in several chunks: dropping the rest froze those objects)
        size_t used = 0;
        while (!unrel_out_.empty()) {
            if (count == 255)
                break;
            auto& [type, payload] = unrel_out_.front();
            if (w.size() + 4 + payload.size() > kMaxPacket) {
                if (count == 0 && used == 0) {
                    recycle_unrel_buf(payload);
                    unrel_out_.pop_front(); // can never fit any packet: drop it
                }
                break;
            }
            w.u8(type);
            w.u8(0);
            w.u16((uint16_t)payload.size());
            w.raw(payload.data(), payload.size());
            count++;
            used++;
            recycle_unrel_buf(payload);
            unrel_out_.pop_front();
        }
    };
    auto pack_reliable = [&]() {
        if (exhausted)
            return;
        for (auto& m : rel_out_) {
            if (m.rel_id - oldest >= kRelWindow)
                break;
            if (!due(m))
                continue;
            if (w.size() + packet::kReliableHeader + m.payload.size() > kMaxPacket || count == 255)
                break;
            if (!peer_seq32 && m.type == MSG_WORLD_CHUNK && !legacy_world_tx_)
                legacy_world_tx_ = seq;
            w.u8(m.type);
            w.u8(m.more ? 3 : 1);
            w.u16((uint16_t)m.payload.size());
            w.u16((uint16_t)m.rel_id);
            w.raw(m.payload.data(), m.payload.size());
            if (m.sends > 0)
                stats.resends++;
            m.sends++;
            m.last_sent = now;
            m.last_seq = seq;
            sp.rel_ids.push_back(m.rel_id);
            count++;
        }
    };
    if (reliable_first && any_rel_due) {
        pack_reliable();
        pack_unreliable();
    } else {
        pack_unreliable();
        pack_reliable();
    }
    w.data[count_pos] = count;
    if (!sp.rel_ids.empty()) {
        sent_rel_.push_back(std::move(sp));
        prune_sent(sent_rel_, kRelSentCap);
        prune_sent(sent_unrel_, kUnrelSentCap);
    } else {
        sent_unrel_.push_back(std::move(sp));
        prune_sent(sent_unrel_, kUnrelSentCap);
        prune_sent(sent_rel_, kRelSentCap);
    }
    stats.bytes_sent += w.data.size();
    out = std::move(w.data);
    last_send_ms_ = now;
    ack_pending_ = false;
    ack_immediate_ = false;
    recv_since_send_ = 0;
    stats.packets_sent++;
    return true;
}

void Connection::prune_sent(std::deque<SentPkt>& q, size_t cap)
{
    while (!q.empty() && (q.front().acked || total_seq_ - q.front().seq64 > kSentSeqMaxAge))
        q.pop_front();
    while (q.size() > cap)
        q.pop_front();
}

void Connection::ack_packet(SentPkt& p, uint32_t now)
{
    if (p.acked)
        return;
    p.acked = true;
    stats.acked++;
    if (!any_acked_ || seq_greater(p.seq, newest_acked_seq_)) {
        newest_acked_seq_ = p.seq;
        any_acked_ = true;
    }
    // NET-10: guard unsigned underflow and clamp ACK RTT sample so one delayed or crafted ACK
    // (retained under kSentSeqMaxAge = 16384) cannot poison SRTT or inflate silent_rto to minutes.
    static constexpr float kMaxRttSampleMs = 5000.f;
    uint32_t raw_ms = (int32_t)(now - p.time) > 0 ? (now - p.time) : 0u;
    float sample = std::min((float)raw_ms, kMaxRttSampleMs);
    rtt_ms = std::min(rtt_ms * 0.9f + sample * 0.1f, kMaxRttSampleMs);
    // BUG-0651: the ring's sample without this game's own read wait (half the time since its previous read)
    float own = 0;
    if (poll_prev_ms) {
        uint32_t from = (int32_t)(p.time - poll_prev_ms) > 0 ? p.time : poll_prev_ms;
        if ((int32_t)(now - from) > 0)
            own = (float)(now - from) * 0.5f;
    }
    rtt_ring[rtt_ring_n++ % kRttRing] = std::max(0.f, sample - own);
    if (!stats.rtt_n || sample < stats.rtt_min)
        stats.rtt_min = sample;
    if (sample > stats.rtt_max)
        stats.rtt_max = sample;
    stats.rtt_sum += sample;
    stats.rtt_n++;
    for (uint64_t id : p.rel_ids) {
        auto it = std::find_if(rel_out_.begin(), rel_out_.end(),
                               [id](const OutMsg& m) { return m.rel_id == id; });
        if (it != rel_out_.end()) {
            rel_out_bytes_ -= it->payload.size();
            rel_out_.erase(it);
        }
    }
}

float Connection::rtt_quantile(float q) const
{
    const size_t n = std::min<size_t>(rtt_ring_n, kRttRing);
    if (n < 16)
        return -1.f;
    float d[kRttRing];
    std::copy(rtt_ring, rtt_ring + n, d);
    size_t k = std::min(n - 1, (size_t)(q * (float)n));
    std::nth_element(d, d + k, d + n);
    return d[k];
}

bool Connection::on_packet(const uint8_t* data, size_t n, uint32_t now, const Deliver& deliver)
{
    if (!looks_valid(data, n))
        return false;
    Reader r(data, n);
    r.u32();
    r.u16();
    if (r.u32() != conn_id)
        return false; // a late packet of an earlier connection from the same address
    uint32_t seq = r.u16();
    uint32_t ack = r.u16();
    AckBits ackbits;
    if (r.left() >= 16) {
        memcpy(&ackbits.lo, r.cur(), 8);
        memcpy(&ackbits.hi, r.cur() + 8, 8);
    }
    r.skip(16);
    uint8_t count = r.u8();
    if (!r.ok())
        return false;

    const unsigned window = ack_window();
    // The first WELCOME may be lost. An unconfirmed peer can still
    // be writing a full 128-bit ACK bitmap here.
    const bool extended = peer_seq32 && !seq32_pending;
    if (extended) {
        seq |= (uint32_t)(ackbits.hi >> 32) << 16;
        ack |= (uint32_t)(ackbits.hi >> 48) << 16;
    }
    // Reject stale datagrams before consuming either their ACKs or a recycled
    // reliable id. A retransmission always has its own fresh packet sequence.
    if (legacy_world_overflow_)
        return false;
    // Unwrap the legacy low word around the latest sequence. Out-of-order
    // packets from immediately before zero still belong to the previous turn.
    if (!extended && have_remote_)
        seq = remote_seq_ + (int16_t)(seq - remote_seq_);
    const uint32_t forward = seq - remote_seq_;
    // A duplicate legacy ACK can arrive even after the WELCOME ACK. An
    // ACK-only packet cannot establish a jump of half a 16-bit turn or more:
    // its high words alone are indistinguishable from the old ACK bitmap.
    const uint32_t max_forward = extended && count ? UINT32_MAX / 2 : UINT16_MAX / 2;
    if (!have_remote_) {
        have_remote_ = true;
        remote_seq_ = seq;
        recv_bits_.clear();
    } else if (forward && forward <= max_forward) {
        recv_bits_.shift(forward);
        if (forward <= kAckWindow)
            recv_bits_.set(forward - 1u);
        remote_seq_ = seq;
    } else {
        const uint32_t age = remote_seq_ - seq;
        // A pre-WELCOME probe may share its low sequence with a real
        // handshake fragment. Enable duplicate filtering only after negotiation.
        if (age > kAckWindow || (peer_seq32 && (!age || recv_bits_.test(age - 1))))
            return true;
        if (age)
            recv_bits_.set(age - 1);
    }

    stats.packets_recv++;
    stats.bytes_recv += n;
    last_recv_ms = now;
    ack_pending_ = true;
    recv_since_send_++;

    // acks for our packets (reliable and unreliable tracked separately so bursts never evict unacked reliable SentPkts)
    auto check_acks = [&](std::deque<SentPkt>& q, size_t cap) {
        prune_sent(q, cap);
        for (auto& p : q) {
            if (p.acked)
                continue;
            const uint32_t diff = extended ? ack - p.seq : (uint16_t)(ack - p.seq);
            if (!diff) {
                ack_packet(p, now);
                continue;
            }
            if (diff <= window && ackbits.test(diff - 1u))
                ack_packet(p, now);
            else if (!p.lost && diff >= kLostAfter && diff <= window) { // counted once (support statistics);
                // further back the ack bits say nothing (a bulk transfer outruns them): not counted
                p.lost = true;
                stats.lost++;
            }
        }
        prune_sent(q, cap);
    };
    check_acks(sent_rel_, kRelSentCap);
    check_acks(sent_unrel_, kUnrelSentCap);

    for (int i = 0; i < count; i++) {
        packet::Message msg;
        if (!msg.read(r))
            return false;
        const auto& [type, flags, len, rel_id, p] = msg;
        if (!(flags & 1)) {
            Reader pr(p, len);
            deliver(type, pr);
            continue;
        }
        if (rel_id == next_rel_expected_) {
            next_rel_expected_++;
            if (!deliver_reliable(seq, type, flags, p, len, deliver))
                return false;
            for (auto it = rel_in_.find(next_rel_expected_); it != rel_in_.end();
                 it = rel_in_.find(next_rel_expected_)) {
                InMsg m = std::move(it->second);
                rel_in_.erase(it);
                next_rel_expected_++;
                if (!deliver_reliable(m.seq, m.type, m.flags, m.payload.data(), m.payload.size(), deliver))
                    return false;
            }
        } else if (seq_greater(rel_id, next_rel_expected_)) {
            // the sender keeps within kRelWindow of the oldest message we lack (see build_packet)
            if ((uint16_t)(rel_id - next_rel_expected_) < kRelWindow && !rel_in_.count(rel_id))
                rel_in_[rel_id] = {type, flags, seq, std::vector<uint8_t>(p, p + len)};
        }
        // else: duplicate of an already delivered message
    }
    return true;
}

} // namespace net
