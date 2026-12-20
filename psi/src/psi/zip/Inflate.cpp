#include "Deflate.h"

#include <array>
#include <cstring>

#include "DeflateTables.h"

#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-libc-call"

namespace psi::zip {

namespace {

using namespace detail;

/// Codes up to this many bits are decoded by one look into a table.
constexpr int FAST_BITS = 10;

/// The bits of the stream, lowest bit of each byte first. Past the end of the data it gives
/// zeros and remembers that it was asked for more than there is.
class BitReader final
{
public:
    BitReader(const uint8_t *data, size_t size) noexcept
        : m_next(data)
        , m_end(data + size)
    {
    }

    /// Have at least 32 bits ready (fewer at the end of the data).
    void fill() noexcept
    {
        while (m_count <= 56 && m_next != m_end) {
            m_bits |= uint64_t(*m_next++) << m_count;
            m_count += 8;
        }
    }

    /// The next bits without taking them; call fill() before.
    uint32_t peek() const noexcept
    {
        return static_cast<uint32_t>(m_bits);
    }

    void skip(int count) noexcept
    {
        if (count > m_count) {
            m_overrun = true;
            m_bits = 0;
            m_count = 0;
            return;
        }
        m_bits >>= count;
        m_count -= count;
    }

    /// Take @p count bits (up to 16).
    uint32_t take(int count) noexcept
    {
        fill();
        const uint32_t value = peek() & ((1u << count) - 1u);
        skip(count);
        return value;
    }

    /// Drop the bits up to the next byte of the data.
    void alignToByte() noexcept
    {
        skip(m_count & 7);
    }

    /// Copy @p count whole bytes; call alignToByte() before. @return false if the data ends first.
    bool copyBytes(uint8_t *to, size_t count) noexcept
    {
        while (count != 0 && m_count >= 8) {
            *to++ = static_cast<uint8_t>(m_bits);
            m_bits >>= 8;
            m_count -= 8;
            --count;
        }
        if (count > static_cast<size_t>(m_end - m_next)) {
            m_overrun = true;
            return false;
        }
        if (count != 0) {
            std::memcpy(to, m_next, count);
            m_next += count;
        }
        return true;
    }

    bool overrun() const noexcept
    {
        return m_overrun;
    }

private:
    const uint8_t *m_next;
    const uint8_t *m_end;
    uint64_t m_bits = 0;
    int m_count = 0;
    bool m_overrun = false;
};

/// A Huffman code given by the lengths of its symbols' codes (RFC 1951, 3.2.2), ready to decode.
class Decoder final
{
public:
    /// @return false if the lengths do not describe a code (more codes of a length than exist).
    bool build(const uint8_t *lengths, int count) noexcept
    {
        std::array<int, MAX_BITS + 2> perLength {};
        m_fast.fill(0);
        for (int i = 0; i < count; ++i) {
            ++perLength[lengths[i]];
        }
        perLength[0] = 0;

        std::array<int, MAX_BITS + 2> nextCode {};
        int code = 0;
        int symbols = 0;
        for (size_t bits = 1; bits <= MAX_BITS; ++bits) {
            nextCode[bits] = code;
            m_firstCode[bits] = static_cast<uint16_t>(code);
            m_firstSymbol[bits] = static_cast<uint16_t>(symbols);
            code += perLength[bits];
            if (code > (1 << bits)) {
                return false; // more codes of this length than there is room for
            }
            m_maxCode[bits] = code << (16 - bits); // first code that is too large, moved to 16 bits
            code <<= 1;
            symbols += perLength[bits];
        }
        m_maxCode[MAX_BITS + 1] = 0x10000;

        for (int symbol = 0; symbol < count; ++symbol) {
            const size_t bits = lengths[symbol];
            if (bits == 0) {
                continue;
            }
            const auto index = static_cast<size_t>(nextCode[bits] - m_firstCode[bits] + m_firstSymbol[bits]);
            m_length[index] = static_cast<uint8_t>(bits);
            m_symbol[index] = static_cast<uint16_t>(symbol);
            if (bits <= FAST_BITS) {
                // the code as it arrives (first bit lowest), followed by every possible rest
                const auto entry = static_cast<uint16_t>((bits << 9) | static_cast<size_t>(symbol));
                for (uint32_t at = reverseBits(static_cast<uint32_t>(nextCode[bits]), static_cast<int>(bits)); at < (1u << FAST_BITS);
                     at += 1u << bits) {
                    m_fast[at] = entry;
                }
            }
            ++nextCode[bits];
        }
        return true;
    }

    /// @return the next symbol, or -1 if the bits are no code.
    int decode(BitReader &in) const noexcept
    {
        in.fill();
        const uint32_t bits = in.peek();
        const uint16_t entry = m_fast[bits & ((1u << FAST_BITS) - 1u)];
        if (entry != 0) {
            in.skip(entry >> 9);
            return entry & 511;
        }

        // A longer code: compare it, first bit highest, with the first code of each length.
        const int code = static_cast<int>(reverseBits(bits & 0xFFFFu, 16));
        size_t length = FAST_BITS + 1;
        while (code >= m_maxCode[length]) {
            ++length;
        }
        if (length > MAX_BITS) {
            return -1;
        }
        const int index = (code >> (16 - length)) - m_firstCode[length] + m_firstSymbol[length];
        if (index < 0 || index >= LITERALS || m_length[static_cast<size_t>(index)] != length) {
            return -1;
        }
        in.skip(static_cast<int>(length));
        return m_symbol[static_cast<size_t>(index)];
    }

private:
    std::array<uint16_t, 1u << FAST_BITS> m_fast {}; ///< (length << 9) | symbol, 0 for a longer code
    std::array<uint16_t, MAX_BITS + 2> m_firstCode {};
    std::array<int, MAX_BITS + 2> m_maxCode {};
    std::array<uint16_t, MAX_BITS + 2> m_firstSymbol {};
    std::array<uint8_t, LITERALS> m_length {};
    std::array<uint16_t, LITERALS> m_symbol {};
};

/// The result, written at its end; grows the vector in steps and keeps to the limit.
class Output final
{
public:
    Output(std::vector<uint8_t> &out, size_t maxSize) noexcept
        : m_out(out)
        , m_maxSize(maxSize)
    {
        m_out.clear();
    }

    ~Output()
    {
        m_out.resize(m_size);
    }

    Output(const Output &) = delete;
    Output &operator=(const Output &) = delete;

    size_t size() const noexcept
    {
        return m_size;
    }

    /// Room for @p count more bytes. @return false if that is beyond the limit.
    bool reserve(size_t count)
    {
        if (count > m_maxSize - m_size) {
            return false;
        }
        const size_t needed = m_size + count;
        if (needed > m_out.size()) {
            size_t grown = m_out.size() < 4096 ? 4096 : m_out.size() * 2;
            grown = grown < needed ? needed : grown;
            m_out.resize(grown > m_maxSize ? m_maxSize : grown);
        }
        return true;
    }

    /// After reserve(1).
    void put(uint8_t byte) noexcept
    {
        m_out[m_size++] = byte;
    }

    /// After reserve(count): where @p count bytes are to be written; they count as written.
    uint8_t *append(size_t count) noexcept
    {
        uint8_t *at = m_out.data() + m_size;
        m_size += count;
        return at;
    }

    /// After reserve(length): repeat @p length bytes from @p distance back (they may overlap).
    void repeat(size_t distance, size_t length) noexcept
    {
        uint8_t *to = m_out.data() + m_size;
        const uint8_t *from = to - distance;
        if (distance >= length) {
            std::memcpy(to, from, length);
        } else if (distance == 1) {
            std::memset(to, from[0], length);
        } else {
            // the bytes repeat every `distance`: lay the first run, then double what is there
            std::memcpy(to, from, distance);
            for (size_t done = distance; done < length;) {
                const size_t part = done < length - done ? done : length - done;
                std::memcpy(to + done, to, part);
                done += part;
            }
        }
        m_size += length;
    }

private:
    std::vector<uint8_t> &m_out;
    size_t m_maxSize;
    size_t m_size = 0;
};

struct FixedCodes {
    Decoder literals;
    Decoder distances;

    FixedCodes() noexcept
    {
        const auto literalLengths = fixedLiteralLengths();
        literals.build(literalLengths.data(), LITERALS);
        std::array<uint8_t, 32> distanceLengths;
        distanceLengths.fill(5);
        distances.build(distanceLengths.data(), 32);
    }
};

/// Read the two codes of a block of type 2 (RFC 1951, 3.2.7).
InflateResult readDynamicCodes(BitReader &in, Decoder &literals, Decoder &distances) noexcept
{
    const int literalCount = static_cast<int>(in.take(5)) + 257;
    const int distanceCount = static_cast<int>(in.take(5)) + 1;
    const int lengthCount = static_cast<int>(in.take(4)) + 4;
    if (literalCount > 286 || distanceCount > 30) {
        return InflateResult::Corrupt;
    }

    std::array<uint8_t, CODE_LENGTHS> lengthLengths {};
    for (int i = 0; i < lengthCount; ++i) {
        lengthLengths[CODE_LENGTH_ORDER[static_cast<size_t>(i)]] = static_cast<uint8_t>(in.take(3));
    }
    Decoder lengthCode;
    if (!lengthCode.build(lengthLengths.data(), CODE_LENGTHS)) {
        return InflateResult::Corrupt;
    }

    // The lengths of both codes follow as one sequence; a repeat may go from one into the other.
    std::array<uint8_t, 286 + 30> lengths {};
    const int total = literalCount + distanceCount;
    for (int at = 0; at < total;) {
        const int symbol = lengthCode.decode(in);
        if (in.overrun()) {
            return InflateResult::Truncated;
        }
        if (symbol < 0 || symbol > 18) {
            return InflateResult::Corrupt;
        }
        if (symbol < 16) {
            lengths[static_cast<size_t>(at++)] = static_cast<uint8_t>(symbol);
            continue;
        }
        uint8_t value = 0;
        int repeat = 0;
        if (symbol == 16) {
            if (at == 0) {
                return InflateResult::Corrupt; // nothing to repeat
            }
            value = lengths[static_cast<size_t>(at - 1)];
            repeat = 3 + static_cast<int>(in.take(2));
        } else if (symbol == 17) {
            repeat = 3 + static_cast<int>(in.take(3));
        } else {
            repeat = 11 + static_cast<int>(in.take(7));
        }
        if (repeat > total - at) {
            return InflateResult::Corrupt;
        }
        for (; repeat > 0; --repeat) {
            lengths[static_cast<size_t>(at++)] = value;
        }
    }
    if (in.overrun()) {
        return InflateResult::Truncated;
    }
    if (lengths[END_OF_BLOCK] == 0) {
        return InflateResult::Corrupt; // a block that cannot end
    }
    if (!literals.build(lengths.data(), literalCount) || !distances.build(lengths.data() + literalCount, distanceCount)) {
        return InflateResult::Corrupt;
    }
    return InflateResult::Ok;
}

/// Decode the literals and matches of one block up to its end symbol.
InflateResult inflateBlock(BitReader &in, Output &out, const Decoder &literals, const Decoder &distances)
{
    for (;;) {
        const int symbol = literals.decode(in);
        if (in.overrun()) {
            return InflateResult::Truncated;
        }
        if (symbol < 0) {
            return InflateResult::Corrupt;
        }
        if (symbol < END_OF_BLOCK) {
            if (!out.reserve(1)) {
                return InflateResult::TooBig;
            }
            out.put(static_cast<uint8_t>(symbol));
            continue;
        }
        if (symbol == END_OF_BLOCK) {
            return InflateResult::Ok;
        }

        const size_t lengthIndex = static_cast<size_t>(symbol - 257);
        if (lengthIndex >= LENGTH_BASE.size()) {
            return InflateResult::Corrupt;
        }
        const size_t length = LENGTH_BASE[lengthIndex] + in.take(LENGTH_EXTRA[lengthIndex]);

        const int distanceSymbol = distances.decode(in);
        if (in.overrun()) {
            return InflateResult::Truncated;
        }
        if (distanceSymbol < 0 || distanceSymbol >= DISTANCES) {
            return InflateResult::Corrupt;
        }
        const auto distanceIndex = static_cast<size_t>(distanceSymbol);
        const size_t distance = DISTANCE_BASE[distanceIndex] + in.take(DISTANCE_EXTRA[distanceIndex]);
        if (in.overrun()) {
            return InflateResult::Truncated;
        }
        if (distance > out.size()) {
            return InflateResult::Corrupt; // reaches back before the start of the result
        }
        if (!out.reserve(length)) {
            return InflateResult::TooBig;
        }
        out.repeat(distance, length);
    }
}

} // namespace

InflateResult inflate(const void *data, size_t size, std::vector<uint8_t> &result, size_t maxSize)
{
    static const FixedCodes fixed;

    BitReader in(static_cast<const uint8_t *>(data), size);
    Output out(result, maxSize);
    Decoder literals;
    Decoder distances;

    for (bool last = false; !last;) {
        last = in.take(1) != 0;
        const uint32_t type = in.take(2);
        if (in.overrun()) {
            return InflateResult::Truncated;
        }

        if (type == 0) {
            // stored: the length, the length inverted, the bytes
            in.alignToByte();
            const uint32_t length = in.take(16);
            const uint32_t inverted = in.take(16);
            if (in.overrun()) {
                return InflateResult::Truncated;
            }
            if ((length ^ inverted) != 0xFFFFu) {
                return InflateResult::Corrupt;
            }
            if (!out.reserve(length)) {
                return InflateResult::TooBig;
            }
            if (!in.copyBytes(out.append(length), length)) {
                return InflateResult::Truncated;
            }
            continue;
        }

        InflateResult block = InflateResult::Corrupt; // type 3 is not defined
        if (type == 1) {
            block = inflateBlock(in, out, fixed.literals, fixed.distances);
        } else if (type == 2) {
            block = readDynamicCodes(in, literals, distances);
            if (block == InflateResult::Ok) {
                block = inflateBlock(in, out, literals, distances);
            }
        }
        if (block != InflateResult::Ok) {
            return block;
        }
    }
    return InflateResult::Ok;
}

} // namespace psi::zip
