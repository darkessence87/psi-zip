#include "Crc32.h"

#include <array>

#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

namespace psi::zip {

namespace {

/// Eight tables: table[k][b] is the checksum of byte b followed by k zero bytes. They let the
/// loop take eight bytes of the data in one step.
struct Tables {
    std::array<std::array<uint32_t, 256>, 8> t {};

    constexpr Tables() noexcept
    {
        for (uint32_t i = 0; i < 256; ++i) {
            uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
            t[0][i] = c;
        }
        for (uint32_t i = 0; i < 256; ++i) {
            for (size_t k = 1; k < 8; ++k) {
                t[k][i] = t[0][t[k - 1][i] & 0xFFu] ^ (t[k - 1][i] >> 8);
            }
        }
    }
};

constexpr Tables TABLES;

} // namespace

uint32_t crc32(const void *data, size_t size, uint32_t crc) noexcept
{
    const auto &t = TABLES.t;
    const auto *p = static_cast<const uint8_t *>(data);
    uint32_t c = ~crc;

    while (size >= 8) {
        // byte by byte, so the result does not depend on the byte order of the machine
        const uint32_t low = c ^ (uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24);
        c = t[7][low & 0xFFu] ^ t[6][(low >> 8) & 0xFFu] ^ t[5][(low >> 16) & 0xFFu] ^ t[4][low >> 24] ^ t[3][p[4]]
            ^ t[2][p[5]] ^ t[1][p[6]] ^ t[0][p[7]];
        p += 8;
        size -= 8;
    }
    while (size-- != 0) {
        c = t[0][(c ^ *p++) & 0xFFu] ^ (c >> 8);
    }
    return ~c;
}

} // namespace psi::zip
