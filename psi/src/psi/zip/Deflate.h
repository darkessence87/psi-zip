#pragma once

#include <cstddef>
#include <cstdint>
#include <limits>
#include <vector>

namespace psi::zip {

/// How inflate() ended.
enum class InflateResult : uint8_t
{
    Ok,        ///< the whole stream was decoded
    Truncated, ///< the data ends before the stream does
    Corrupt,   ///< the data is not a Deflate stream
    TooBig,    ///< the result would be larger than the limit given
};

/**
 * @brief Decompress a raw Deflate stream (RFC 1951; what a ZIP entry of method 8 holds, without
 *        the header and checksum of zlib or gzip).
 *
 * The data is not trusted: whatever it holds, the call ends with one of the results and writes
 * nothing outside @p out. Bytes after the end of the stream are ignored.
 *
 * @param data the compressed bytes
 * @param size their number
 * @param out receives the result (what it held before is dropped); holds what was decoded so far
 *        when the call fails
 * @param maxSize the largest result that is accepted. Deflate can turn 1 MB into 1 GB, so give
 *        the size you expect when the data comes from outside
 */
InflateResult inflate(const void *data, size_t size, std::vector<uint8_t> &out,
                      size_t maxSize = (std::numeric_limits<size_t>::max)());

/**
 * @brief Compress into a raw Deflate stream (RFC 1951).
 *
 * @param data the bytes to compress
 * @param size their number
 * @param level 0 stores the data as it is, 1 is the fastest compression, 9 the smallest result;
 *        other values are taken as the nearest of these
 * @return the stream; inflate() gives the data back
 */
std::vector<uint8_t> deflate(const void *data, size_t size, int level = 6);

} // namespace psi::zip
