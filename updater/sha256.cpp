#include "sha256.h"

#include "../sdk/include/sc_crypto.hpp"

namespace upd {

std::string sha256_hex(const uint8_t* p, size_t n)
{
    return sc::sha256_hex(p, n);
}

} // namespace upd
