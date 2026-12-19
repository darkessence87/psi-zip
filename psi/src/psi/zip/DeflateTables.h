#pragma once

#include <array>
#include <cstdint>

namespace psi::zip::detail {

// The alphabets of Deflate (RFC 1951, 3.2.5 - 3.2.7).

inline constexpr int LITERALS = 288;     ///< literal/length symbols, 286 and 287 never occur
inline constexpr int DISTANCES = 30;     ///< distance symbols in use (32 can be coded)
inline constexpr int CODE_LENGTHS = 19;  ///< symbols of the code that describes the other two
inline constexpr int END_OF_BLOCK = 256; ///< literal/length symbol that ends a block
inline constexpr int MAX_BITS = 15;      ///< longest literal/length or distance code
inline constexpr int MAX_CODE_LENGTH_BITS = 7;

inline constexpr int MIN_MATCH = 3;
inline constexpr int MAX_MATCH = 258;
inline constexpr uint32_t WINDOW = 32768; ///< how far back a match may reach

/// Length symbol 257 + i stands for LENGTH_BASE[i] plus a number of LENGTH_EXTRA[i] bits.
inline constexpr std::array<uint16_t, 29> LENGTH_BASE = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                                         31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
inline constexpr std::array<uint8_t, 29> LENGTH_EXTRA = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                                         2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};

/// Distance symbol i stands for DISTANCE_BASE[i] plus a number of DISTANCE_EXTRA[i] bits.
inline constexpr std::array<uint16_t, 30> DISTANCE_BASE = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,
                                                           33,  49,  65,  97,  129, 193,  257,  385,  513,  769,
                                                           1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
inline constexpr std::array<uint8_t, 30> DISTANCE_EXTRA = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                                           6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

/// The order in which the lengths of the code length symbols are stored.
inline constexpr std::array<uint8_t, 19> CODE_LENGTH_ORDER = {16, 17, 18, 0, 8,  7, 9,  6, 10, 5,
                                                              11, 4,  12, 3, 13, 2, 14, 1, 15};

/// The code lengths of the fixed literal/length code (block type 1).
constexpr std::array<uint8_t, LITERALS> fixedLiteralLengths() noexcept
{
    std::array<uint8_t, LITERALS> lengths {};
    for (size_t i = 0; i < lengths.size(); ++i) {
        lengths[i] = i < 144 ? 8 : i < 256 ? 9 : i < 280 ? 7 : 8;
    }
    return lengths;
}

/// @brief The lowest @p count bits of @p code in the opposite order.
constexpr uint32_t reverseBits(uint32_t code, int count) noexcept
{
    uint32_t result = 0;
    for (int i = 0; i < count; ++i) {
        result = (result << 1) | (code & 1u);
        code >>= 1;
    }
    return result;
}

} // namespace psi::zip::detail
