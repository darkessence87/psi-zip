#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

namespace psi::zip::detail {

// The records of a ZIP archive (APPNOTE.TXT, 4.3). All numbers are little-endian.

inline constexpr uint32_t LOCAL_HEADER = 0x04034b50;   ///< before the content of each file
inline constexpr uint32_t CENTRAL_HEADER = 0x02014b50; ///< one per file in the table of contents
inline constexpr uint32_t END_RECORD = 0x06054b50;     ///< the last record of the archive
inline constexpr uint32_t ZIP64_LOCATOR = 0x07064b50;

inline constexpr size_t LOCAL_HEADER_SIZE = 30;
inline constexpr size_t CENTRAL_HEADER_SIZE = 46;
inline constexpr size_t END_RECORD_SIZE = 22;
inline constexpr size_t MAX_COMMENT = 65535;

inline constexpr uint16_t METHOD_STORED = 0;
inline constexpr uint16_t METHOD_DEFLATE = 8;

inline constexpr uint16_t FLAG_ENCRYPTED = 1u << 0;
inline constexpr uint16_t FLAG_UTF8 = 1u << 11;

inline constexpr uint16_t VERSION = 20;       ///< 2.0: directories and Deflate
inline constexpr uint16_t DOS_DATE = 0x0021;  ///< 1980-01-01
inline constexpr uint32_t ATTR_DIRECTORY = 0x10;

inline constexpr uint64_t MAX_32 = 0xFFFFFFFFu;
inline constexpr size_t MAX_FILES = 65535;
inline constexpr size_t MAX_NAME = 65535;

inline uint16_t get16(const uint8_t *p) noexcept
{
    return static_cast<uint16_t>(p[0] | p[1] << 8);
}

inline uint32_t get32(const uint8_t *p) noexcept
{
    return uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
}

inline void put16(std::string &out, uint32_t value)
{
    out.push_back(static_cast<char>(value & 0xFFu));
    out.push_back(static_cast<char>((value >> 8) & 0xFFu));
}

inline void put32(std::string &out, uint32_t value)
{
    put16(out, value & 0xFFFFu);
    put16(out, value >> 16);
}

} // namespace psi::zip::detail

#pragma clang diagnostic pop
