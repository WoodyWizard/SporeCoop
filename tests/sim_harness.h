// Tier 2 Deterministic Multi-Peer Network Chaos Simulator (tests/sim_harness.h).
// Runs 2..4 real net::Session instances in a single process over an in-memory VirtualRouter with:
//   - Hard UDP MTU enforcement (fails on any outgoing datagram > kMaxPacket)
//   - Shared host-egress token-bucket shaper (1 host -> N guests competing for one uplink)
//   - Asymmetric per-direction latency, jitter, Gilbert-Elliott burst loss, deterministic reordering & duplication
//   - Mid-session NAT ephemeral-port rebinding
//   - Deterministic virtual clock (no wall-clock sleeps, 100% reproducible by seed)
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <queue>
#include <string>
#include <unordered_map>
#include <vector>

#include "net/protocol.h"
#include "net/session.h"
#include "net/transport.h"

namespace sim {

struct Rng {
    uint64_t s;
    explicit Rng(uint64_t seed = 1) : s(seed ? seed : 1) {}
    uint32_t u32()
    {
        s ^= s << 13;
        s ^= s >> 7;
        s ^= s << 17;
        return (uint32_t)s;
    }
    double f01() { return (double)(u32() & 0xFFFFFFu) / 16777216.0; }
    uint32_t below(uint32_t n) { return n ? u32() % n : 0; }
    int range(int lo, int hi) { return lo + (int)below((uint32_t)(hi - lo + 1)); }
};

struct LinkProfile {
    uint32_t delay_ms = 0;
    uint32_t jitter_ms = 0;
    double loss = 0.0;
    double dup = 0.0;
    double reorder = 0.0;       // probability of delaying a datagram by reorder_ms to force out-of-order delivery
    uint32_t reorder_ms = 40;
    uint32_t burst_every_ms = 0; // periodic Gilbert-Elliott style loss burst
    uint32_t burst_dur_ms = 0;
    double burst_loss = 0.0;
    uint32_t rate_kbps = 0;     // 0 = unlimited; shared across all packets sent by this source
    uint32_t max_queue_bytes = 64 * 1024;
    uint32_t mtu_bytes = net::kMaxPacket; // hard UDP payload limit (1200 B)
};

struct InFlight {
    uint32_t deliver_ms = 0;
    uint64_t seq = 0;
    net::Endpoint from;
    net::Endpoint to;
    std::vector<uint8_t> data;
    bool operator>(const InFlight& o) const
    {
        if (deliver_ms != o.deliver_ms)
            return deliver_ms > o.deliver_ms;
        return seq > o.seq;
    }
};

struct RouterStats {
    uint64_t sent = 0;
    uint64_t delivered = 0;
    uint64_t dropped_loss = 0;
    uint64_t dropped_queue = 0;
    uint64_t dropped_mtu = 0;
    uint64_t reordered = 0;
    uint64_t duplicated = 0;
    uint32_t max_datagram = 0;
};

class VirtualRouter {
public:
    static inline VirtualRouter* active_ = nullptr;
    static uint32_t clock_now() { return active_ ? active_->now_ms : 0; }

    uint32_t now_ms = 1000;
    Rng rng;
    LinkProfile host_up;   // host -> guests (shared host uplink)
    LinkProfile guest_up;  // guests -> host
    uint16_t host_port = 47810;
    RouterStats stats;

    explicit VirtualRouter(uint64_t seed = 1) : rng(seed) {}

    uint16_t alloc_port()
    {
        uint16_t p = next_ephemeral_++;
        while (inboxes_.count(p))
            p = next_ephemeral_++;
        return p;
    }

    void bind_port(uint16_t port) { inboxes_[port]; }

    void unbind_port(uint16_t port) { inboxes_.erase(port); }

    bool send(const net::Endpoint& from, const net::Endpoint& to, const void* data, size_t n)
    {
        stats.sent++;
        if (n > stats.max_datagram)
            stats.max_datagram = (uint32_t)n;
        const LinkProfile& lp = (from.port == host_port) ? host_up : guest_up;
        if (lp.mtu_bytes > 0 && n > lp.mtu_bytes) {
            stats.dropped_mtu++;
            return true; // UDP silently drops oversize datagrams on path MTU blackhole
        }
        // Check loss + periodic burst loss
        double p_loss = lp.loss;
        if (lp.burst_every_ms > 0 && lp.burst_dur_ms > 0 && (now_ms % lp.burst_every_ms) < lp.burst_dur_ms)
            p_loss = std::max(p_loss, lp.burst_loss);
        if (p_loss > 0.0 && rng.f01() < p_loss) {
            stats.dropped_loss++;
            return true;
        }
        // Shared source-side egress rate shaper (all host->guest packets share ONE host_up bucket!)
        uint32_t tx_finish = now_ms;
        if (lp.rate_kbps > 0) {
            uint32_t& busy_until = (from.port == host_port) ? host_busy_until_ : guest_busy_until_[from.port];
            uint32_t start = std::max(now_ms, busy_until);
            uint32_t q_ms = start - now_ms;
            uint64_t q_bytes = (uint64_t)q_ms * lp.rate_kbps / 8u;
            if (lp.max_queue_bytes > 0 && q_bytes + n > lp.max_queue_bytes) {
                stats.dropped_queue++;
                return true;
            }
            uint32_t ser_ms = (uint32_t)(((uint64_t)n * 8u + lp.rate_kbps - 1u) / lp.rate_kbps);
            if (ser_ms == 0)
                ser_ms = 1;
            busy_until = start + ser_ms;
            tx_finish = busy_until;
        }

        auto schedule_one = [&](uint32_t extra_delay) {
            int jit = lp.jitter_ms ? rng.range(-(int)lp.jitter_ms, (int)lp.jitter_ms) : 0;
            int d = (int)lp.delay_ms + jit + (int)extra_delay;
            if (d < 0)
                d = 0;
            InFlight f;
            f.deliver_ms = tx_finish + (uint32_t)d;
            f.seq = ++seq_;
            f.from = from;
            f.to = to;
            f.data.assign((const uint8_t*)data, (const uint8_t*)data + n);
            pq_.push(std::move(f));
        };

        uint32_t extra = 0;
        if (lp.reorder > 0.0 && rng.f01() < lp.reorder) {
            extra = lp.reorder_ms;
            stats.reordered++;
        }
        schedule_one(extra);
        if (lp.dup > 0.0 && rng.f01() < lp.dup) {
            stats.duplicated++;
            schedule_one(extra + 5 + rng.below(20));
        }
        return true;
    }

    void deliver_due()
    {
        while (!pq_.empty() && pq_.top().deliver_ms <= now_ms) {
            InFlight f = pq_.top();
            pq_.pop();
            auto it = inboxes_.find(f.to.port);
            if (it != inboxes_.end()) {
                it->second.push_back({f.from, std::move(f.data)});
                stats.delivered++;
            }
        }
    }

    int recv(uint16_t port, net::Endpoint& from, void* buf, size_t cap)
    {
        deliver_due();
        auto it = inboxes_.find(port);
        if (it == inboxes_.end() || it->second.empty())
            return 0;
        auto pkt = std::move(it->second.front());
        it->second.pop_front();
        from = pkt.first;
        if (pkt.second.size() > cap)
            return net::Session::kRecvSkipped;
        std::memcpy(buf, pkt.second.data(), pkt.second.size());
        return (int)pkt.second.size();
    }

    void advance(uint32_t dt_ms)
    {
        now_ms += dt_ms;
        deliver_due();
    }

private:
    uint16_t next_ephemeral_ = 50000;
    uint64_t seq_ = 0;
    uint32_t host_busy_until_ = 0;
    std::unordered_map<uint16_t, uint32_t> guest_busy_until_;
    std::priority_queue<InFlight, std::vector<InFlight>, std::greater<InFlight>> pq_;
    std::unordered_map<uint16_t, std::deque<std::pair<net::Endpoint, std::vector<uint8_t>>>> inboxes_;
};

class SimTransport : public net::Transport {
public:
    explicit SimTransport(VirtualRouter& r, uint32_t ip_be = 0x0100007Fu) : router_(r), ip_(ip_be) {}
    ~SimTransport() override { close(); }

    bool open(uint16_t port, std::string* err) override
    {
        close();
        port_ = port ? port : router_.alloc_port();
        router_.bind_port(port_);
        open_ = true;
        if (err)
            err->clear();
        return true;
    }

    void close() override
    {
        if (open_) {
            router_.unbind_port(port_);
            open_ = false;
            port_ = 0;
        }
    }

    // Simulate a carrier-grade NAT ephemeral-port rebind mid-session
    uint16_t nat_rebind()
    {
        if (!open_)
            return 0;
        router_.unbind_port(port_);
        port_ = router_.alloc_port();
        router_.bind_port(port_);
        return port_;
    }

    bool send_to(const net::Endpoint& to, const void* data, size_t n) override
    {
        if (!open_)
            return false;
        return router_.send({ip_, port_}, to, data, n);
    }

    int recv_from(net::Endpoint& from, void* buf, size_t cap) override
    {
        if (!open_)
            return 0;
        return router_.recv(port_, from, buf, cap);
    }

    uint16_t local_port() const override { return port_; }

private:
    VirtualRouter& router_;
    uint32_t ip_;
    uint16_t port_ = 0;
    bool open_ = false;
};

struct PeerNode {
    std::unique_ptr<SimTransport> transport;
    net::Session sess;
    uint32_t tick_period_ms = 16; // 60 fps default; set 66 for 15 fps degraded peer
    uint32_t next_tick_ms = 0;
    bool online = true;

    explicit PeerNode(VirtualRouter& r, uint32_t tick_ms = 16) : tick_period_ms(tick_ms)
    {
        VirtualRouter::active_ = &r;
        transport = std::make_unique<SimTransport>(r);
        sess.set_transport(transport.get());
        sess.clock = &VirtualRouter::clock_now;
    }

    void maybe_tick(uint32_t now_ms)
    {
        if (!online)
            return;
        if (next_tick_ms == 0)
            next_tick_ms = now_ms;
        if (now_ms >= next_tick_ms) {
            sess.update();
            // BUG-1994: preserve virtual frame phase instead of drifting by (now_ms - next_tick_ms) every tick;
            // resync to now_ms only after a stall wider than two periods.
            next_tick_ms = (now_ms - next_tick_ms < 2u * tick_period_ms)
                               ? (next_tick_ms + tick_period_ms)
                               : (now_ms + tick_period_ms);
        }
    }
};

} // namespace sim
