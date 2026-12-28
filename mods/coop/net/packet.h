// Framing shared by the session's HELLO probe and the connection's receiver.
#pragma once

#include "buffer.h"

namespace net::packet {

// magic, protocol, connection, sequence, ACK, ACK bits and message count
constexpr size_t kHeader = 4 + 2 + 4 + 2 + 2 + 16 + 1;
constexpr size_t kReliableHeader = 1 + 1 + 2 + 2; // type, flags, length, reliable id

struct Message {
    uint8_t type, flags;
    uint16_t len, rel_id;
    const uint8_t* data;

    bool read(Reader& r)
    {
        type = r.u8();
        flags = r.u8();
        len = r.u16();
        rel_id = (flags & 1) ? r.u16() : 0;
        data = r.cur();
        return r.skip(len);
    }
};

} // namespace net::packet
