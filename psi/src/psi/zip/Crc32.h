#pragma once

#include <cstddef>
#include <cstdint>

namespace psi::zip {

/**
 * @brief CRC-32 as used by ZIP, gzip and PNG (polynomial 0xEDB88320).
 *
 * @param data bytes to add
 * @param size number of bytes
 * @param crc the result of an earlier call, to go on with the next part of the data (0 to start)
 * @return the checksum of everything given so far
 */
uint32_t crc32(const void *data, size_t size, uint32_t crc = 0) noexcept;

} // namespace psi::zip
