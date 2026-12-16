// The local IPv4 addresses (the "Friends connect to" hint, the LAN scan's broadcast targets),
// BUG-0286: GetAdaptersAddresses crashed the game inside Wine's nsi.dll (a memcpy with a garbage
// count from the \\.\Nsi device reply) on the main thread, from the co-op window's refresh.
// With the fix (core.adapters) the lookup runs on a worker thread of its own, at most once per
// kMaxAgeMs and only when asked (not at start). Under Wine it never calls iphlpapi (several games
// of one bottle made Wine's nsi return garbage): sockets give the addresses. On Windows
// GetAdaptersAddresses with the documented ERROR_BUFFER_OVERFLOW retry, one at a time per session
// (named mutex). A fault guard: a fault inside a lookup ends the worker (the list keeps its last
// value, no more lookups this run), never the game.
// The main thread only reads the last list. Off: the old synchronous lookup every 10 s.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "sporekit.h"

namespace adapters {

struct Addr {
    std::string ip;
    uint32_t broadcast; // network byte order
    bool is_vpn = false; // BUG-1853: known gaming/tunnel VPN (Radmin, Tailscale, Hamachi, ZeroTier, WireGuard, ...)
};

void init(const SkHost* host, SkMod* mod); // no lookup yet: the first list() starts one
// the last known addresses (main thread). With the fix: never calls GetAdaptersAddresses here,
// starts a background lookup when the list is older than kMaxAgeMs.
std::vector<Addr> list();
// BUG-1853: IPv4 classification helpers so UI can show a concise LAN-only VPN hint when no VPN/public IP is present.
bool is_vpn_ip(const std::string& ip);
bool is_private_lan_ip(const std::string& ip);
bool only_private_lan(const std::vector<Addr>& addrs);
bool only_private_lan();
uint32_t generation(); // changes when a lookup brought a new list (fix on; 0 with the fix off)
int command(int argc, const char* const* argv, SkOut* out); // coop.adapters
int shutdown();                                              // unload: lookups still running

} // namespace adapters
