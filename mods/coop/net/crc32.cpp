#include "protocol.h"

#include "../../../sdk/include/sc_crypto.hpp"

namespace net {

uint32_t crc32_update(uint32_t crc, const uint8_t* p, size_t n)
{
    return sc::crc32_update(crc, p, n);
}

} // namespace net
