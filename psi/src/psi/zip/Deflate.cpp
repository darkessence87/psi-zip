#include "Deflate.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>

#include "DeflateTables.h"

#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"
#pragma clang diagnostic ignored "-Wunsafe-buffer-usage-in-libc-call"

namespace psi::zip {

namespace {

using namespace detail;

/// How hard the search for matches tries at each level.
struct Effort {
    int maxChain;      ///< earlier places with the same start that are looked at
    size_t niceLength; ///< a match this long is taken without looking further
    size_t lazyBelow;  ///< after a match shorter than this the next position is looked at too; 0: never
    size_t goodLength; ///< after a match this long the look at the next position is four times shorter
};

constexpr std::array<Effort, 10> EFFORT = {{
    {0, 0, 0, 0},
    {4, 8, 0, 0},
    {6, 16, 0, 0},
    {12, 32, 0, 0},
    {16, 16, 4, 4},
    {32, 32, 16, 8},
    {128, 128, 16, 8},
    {256, 128, 32, 8},
    {1024, 258, 128, 32},
    {4096, 258, 258, 32},
}};

constexpr size_t HASH_BITS = 15;
constexpr size_t HASH_SIZE = size_t(1) << HASH_BITS;
constexpr size_t WINDOW_MASK = WINDOW - 1;
constexpr size_t MAX_DISTANCE = WINDOW - 1;      ///< kept one short so a distance fits 15 bits
constexpr size_t BLOCK_TOKENS = 65536;           ///< literals and matches per block
constexpr size_t FAR_FOR_SHORTEST_MATCH = 4096;  ///< a match of 3 from further back costs more than 3 literals
constexpr size_t STORED_MAX = 65535;             ///< bytes in one stored block

/// Length 3..258 -> index of its length symbol (0..28).
constexpr std::array<uint8_t, 259> makeLengthSymbols() noexcept
{
    std::array<uint8_t, 259> table {};
    for (size_t symbol = 0; symbol < LENGTH_BASE.size(); ++symbol) {
        const size_t last = symbol + 1 < LENGTH_BASE.size() ? LENGTH_BASE[symbol + 1] - 1u : 258u;
        for (size_t length = LENGTH_BASE[symbol]; length <= last; ++length) {
            table[length] = static_cast<uint8_t>(symbol);
        }
    }
    table[258] = 28;
    return table;
}

/// Distance - 1 below 256 -> its symbol; (distance - 1) >> 7 at 256 and up -> its symbol.
constexpr std::array<uint8_t, 512> makeDistanceSymbols() noexcept
{
    std::array<uint8_t, 512> table {};
    for (size_t symbol = 0; symbol < DISTANCE_BASE.size(); ++symbol) {
        const size_t first = DISTANCE_BASE[symbol] - 1u;
        const size_t last = first + (size_t(1) << DISTANCE_EXTRA[symbol]) - 1u;
        for (size_t d = first; d <= last; ++d) {
            if (d < 256) {
                table[d] = static_cast<uint8_t>(symbol);
            } else {
                table[256 + (d >> 7)] = static_cast<uint8_t>(symbol);
            }
        }
    }
    return table;
}

constexpr auto LENGTH_SYMBOL = makeLengthSymbols();
constexpr auto DISTANCE_SYMBOL = makeDistanceSymbols();

size_t distanceSymbol(size_t distance) noexcept
{
    const size_t d = distance - 1;
    return d < 256 ? DISTANCE_SYMBOL[d] : DISTANCE_SYMBOL[256 + (d >> 7)];
}

/// The stream being written, lowest bit of each byte first.
class BitWriter final
{
public:
    explicit BitWriter(std::vector<uint8_t> &out) noexcept
        : m_out(out)
    {
    }

    /// Add the lowest @p count bits of @p value (up to 32).
    void put(uint32_t value, int count)
    {
        m_bits |= uint64_t(value) << m_count;
        m_count += count;
        while (m_count >= 8) {
            m_out.push_back(static_cast<uint8_t>(m_bits));
            m_bits >>= 8;
            m_count -= 8;
        }
    }

    /// Fill the present byte with zero bits.
    void alignToByte()
    {
        if (m_count != 0) {
            m_out.push_back(static_cast<uint8_t>(m_bits));
            m_bits = 0;
            m_count = 0;
        }
    }

    /// After alignToByte().
    void putBytes(const uint8_t *data, size_t size)
    {
        m_out.insert(m_out.end(), data, data + size);
    }

private:
    std::vector<uint8_t> &m_out;
    uint64_t m_bits = 0;
    int m_count = 0;
};

/// A Huffman code for writing: for each symbol the length of its code and the code itself, already
/// turned so that its first bit is the lowest.
template <size_t N>
struct Code {
    std::array<uint8_t, N> length {};
    std::array<uint16_t, N> bits {};
};

/// Give each symbol a code length from how often it occurs, none longer than @p maxBits. A symbol
/// that does not occur gets 0. The code is always complete (at least two symbols get a length),
/// so every decoder accepts it.
template <size_t N>
void makeLengths(const std::array<uint32_t, N> &frequency, int maxBits, std::array<uint8_t, N> &length) noexcept
{
    struct Node {
        uint64_t weight;
        int parent;
    };
    std::array<Node, 2 * N> nodes;
    std::array<int, N> used; // symbols that occur
    int usedCount = 0;
    length.fill(0);
    for (size_t symbol = 0; symbol < N; ++symbol) {
        if (frequency[symbol] != 0) {
            used[static_cast<size_t>(usedCount++)] = static_cast<int>(symbol);
        }
    }
    // a code needs two symbols: add ones that do not occur
    for (size_t symbol = 0; usedCount < 2 && symbol < N; ++symbol) {
        if (frequency[symbol] == 0) {
            used[static_cast<size_t>(usedCount++)] = static_cast<int>(symbol);
        }
    }
    std::sort(used.begin(), used.begin() + usedCount, [&](int a, int b) {
        const auto fa = frequency[static_cast<size_t>(a)];
        const auto fb = frequency[static_cast<size_t>(b)];
        return fa != fb ? fa < fb : a < b;
    });

    // The Huffman tree by the two-queue method: the leaves in rising order, and the joined nodes,
    // which come out in rising order too.
    for (int i = 0; i < usedCount; ++i) {
        const auto f = frequency[static_cast<size_t>(used[static_cast<size_t>(i)])];
        nodes[static_cast<size_t>(i)] = {f == 0 ? 1u : f, -1};
    }
    int leaf = 0;
    int joined = usedCount;
    int next = usedCount;
    const auto takeSmallest = [&]() {
        if (leaf < usedCount
            && (joined >= next || nodes[static_cast<size_t>(leaf)].weight <= nodes[static_cast<size_t>(joined)].weight)) {
            return leaf++;
        }
        return joined++;
    };
    while (next < 2 * usedCount - 1) {
        const int a = takeSmallest();
        const int b = takeSmallest();
        nodes[static_cast<size_t>(next)] = {nodes[static_cast<size_t>(a)].weight + nodes[static_cast<size_t>(b)].weight, -1};
        nodes[static_cast<size_t>(a)].parent = next;
        nodes[static_cast<size_t>(b)].parent = next;
        ++next;
    }

    // Depth of every node from the root down; count the leaves at each depth.
    std::array<int, 2 * N> depth;
    std::array<int, 64> perLength {};
    depth[static_cast<size_t>(next - 1)] = 0;
    for (int i = next - 2; i >= 0; --i) {
        depth[static_cast<size_t>(i)] = depth[static_cast<size_t>(nodes[static_cast<size_t>(i)].parent)] + 1;
        if (i < usedCount) {
            const int d = depth[static_cast<size_t>(i)];
            ++perLength[static_cast<size_t>(d > maxBits ? maxBits : d)];
        }
    }

    // Codes longer than allowed were counted as the longest allowed; that is too many codes.
    // Make room: take a code of a shorter length and put it with one of the longest under a new
    // common start, until the lengths fit exactly.
    uint32_t total = 0;
    for (int bits = maxBits; bits >= 1; --bits) {
        total += static_cast<uint32_t>(perLength[static_cast<size_t>(bits)]) << (maxBits - bits);
    }
    while (total > (1u << maxBits)) {
        --perLength[static_cast<size_t>(maxBits)];
        for (int bits = maxBits - 1; bits >= 1; --bits) {
            if (perLength[static_cast<size_t>(bits)] != 0) {
                --perLength[static_cast<size_t>(bits)];
                perLength[static_cast<size_t>(bits + 1)] += 2;
                break;
            }
        }
        --total;
    }

    // The rarest symbols get the longest codes.
    int at = 0;
    for (int bits = maxBits; bits >= 1; --bits) {
        for (int n = perLength[static_cast<size_t>(bits)]; n > 0; --n) {
            length[static_cast<size_t>(used[static_cast<size_t>(at++)])] = static_cast<uint8_t>(bits);
        }
    }
}

/// The codes that belong to the lengths (RFC 1951, 3.2.2).
template <size_t N>
void makeCodes(Code<N> &code) noexcept
{
    std::array<uint32_t, MAX_BITS + 2> perLength {};
    for (const uint8_t bits : code.length) {
        ++perLength[bits];
    }
    perLength[0] = 0;
    std::array<uint32_t, MAX_BITS + 2> next {};
    uint32_t value = 0;
    for (size_t bits = 1; bits <= MAX_BITS; ++bits) {
        value = (value + perLength[bits - 1]) << 1;
        next[bits] = value;
    }
    for (size_t symbol = 0; symbol < N; ++symbol) {
        const uint8_t bits = code.length[symbol];
        code.bits[symbol] = bits == 0 ? uint16_t(0) : static_cast<uint16_t>(reverseBits(next[bits]++, bits));
    }
}

using LiteralCode = Code<LITERALS>;
using DistanceCode = Code<32>;
using LengthsCode = Code<CODE_LENGTHS>;

struct FixedCodes {
    LiteralCode literals;
    DistanceCode distances;

    FixedCodes() noexcept
    {
        literals.length = fixedLiteralLengths();
        makeCodes(literals);
        distances.length.fill(5);
        makeCodes(distances);
    }
};

/// A literal is its byte; a match has the top bit, the length in bits 16..24, distance - 1 below.
constexpr uint32_t MATCH = 0x80000000u;

/// The two codes of a block of type 2 in the form they are stored in (RFC 1951, 3.2.7).
struct DynamicHeader {
    LengthsCode lengthsCode;
    std::array<uint8_t, 286 + 30> symbols {}; ///< code length symbols 0..18
    std::array<uint8_t, 286 + 30> extra {};   ///< the repeat count that follows 16, 17, 18
    size_t symbolCount = 0;
    int literalCount = 257;
    int distanceCount = 1;
    int lengthCount = 4;
    uint64_t bits = 0; ///< size of the header

    void build(const LiteralCode &literals, const DistanceCode &distances) noexcept
    {
        literalCount = 286;
        while (literalCount > 257 && literals.length[static_cast<size_t>(literalCount - 1)] == 0) {
            --literalCount;
        }
        distanceCount = 30;
        while (distanceCount > 1 && distances.length[static_cast<size_t>(distanceCount - 1)] == 0) {
            --distanceCount;
        }

        std::array<uint8_t, 286 + 30> all {};
        const auto total = static_cast<size_t>(literalCount + distanceCount);
        std::memcpy(all.data(), literals.length.data(), static_cast<size_t>(literalCount));
        std::memcpy(all.data() + literalCount, distances.length.data(), static_cast<size_t>(distanceCount));

        // runs of equal lengths become 16 (repeat the last 3-6 times), 17 and 18 (3-10, 11-138 zeros)
        std::array<uint32_t, CODE_LENGTHS> frequency {};
        symbolCount = 0;
        const auto add = [&](size_t symbol, size_t repeat) {
            symbols[symbolCount] = static_cast<uint8_t>(symbol);
            extra[symbolCount] = static_cast<uint8_t>(repeat);
            ++symbolCount;
            ++frequency[symbol];
        };
        for (size_t at = 0; at < total;) {
            const uint8_t value = all[at];
            size_t run = 1;
            while (at + run < total && all[at + run] == value) {
                ++run;
            }
            at += run;
            if (value == 0) {
                while (run >= 11) {
                    const size_t n = run > 138 ? 138 : run;
                    add(18, n - 11);
                    run -= n;
                }
                if (run >= 3) {
                    add(17, run - 3);
                    run = 0;
                }
            } else {
                add(value, 0);
                --run;
                while (run >= 3) {
                    const size_t n = run > 6 ? 6 : run;
                    add(16, n - 3);
                    run -= n;
                }
            }
            for (; run > 0; --run) {
                add(value, 0);
            }
        }

        makeLengths(frequency, MAX_CODE_LENGTH_BITS, lengthsCode.length);
        makeCodes(lengthsCode);
        lengthCount = CODE_LENGTHS;
        while (lengthCount > 4 && lengthsCode.length[CODE_LENGTH_ORDER[static_cast<size_t>(lengthCount - 1)]] == 0) {
            --lengthCount;
        }

        bits = 5 + 5 + 4 + 3u * static_cast<uint64_t>(lengthCount);
        for (size_t symbol = 0; symbol < CODE_LENGTHS; ++symbol) {
            const uint64_t more = symbol == 16 ? 2 : symbol == 17 ? 3 : symbol == 18 ? 7 : 0;
            bits += frequency[symbol] * (lengthsCode.length[symbol] + more);
        }
    }

    void write(BitWriter &out) const
    {
        out.put(static_cast<uint32_t>(literalCount - 257), 5);
        out.put(static_cast<uint32_t>(distanceCount - 1), 5);
        out.put(static_cast<uint32_t>(lengthCount - 4), 4);
        for (size_t i = 0; i < static_cast<size_t>(lengthCount); ++i) {
            out.put(lengthsCode.length[CODE_LENGTH_ORDER[i]], 3);
        }
        for (size_t i = 0; i < symbolCount; ++i) {
            const size_t symbol = symbols[i];
            out.put(lengthsCode.bits[symbol], lengthsCode.length[symbol]);
            if (symbol == 16) {
                out.put(extra[i], 2);
            } else if (symbol == 17) {
                out.put(extra[i], 3);
            } else if (symbol == 18) {
                out.put(extra[i], 7);
            }
        }
    }
};

class Compressor final
{
public:
    Compressor(const uint8_t *data, size_t size, const Effort &effort, std::vector<uint8_t> &out)
        : m_data(data)
        , m_size(size)
        , m_effort(effort)
        , m_out(out)
        , m_head(HASH_SIZE, 0)
        , m_previous(WINDOW, 0)
    {
        m_tokens.reserve(BLOCK_TOKENS);
    }

    void run()
    {
        const int maxChain = m_effort.maxChain;
        size_t at = 0;
        Match match = lookAt(at, 0, maxChain);
        while (at < m_size) {
            if (m_tokens.size() >= BLOCK_TOKENS) {
                writeBlock(at, false);
            }
            if (match.length < MIN_MATCH) {
                addLiteral(m_data[at]);
                ++at;
            } else {
                size_t inserted = at + 1; // first position of the match not yet in the table
                if (match.length < m_effort.lazyBelow && at + 1 < m_size) {
                    // only a longer match is of use here, and after a good one less work is put in
                    const Match next = lookAt(at + 1, match.length, match.length >= m_effort.goodLength ? maxChain >> 2 : maxChain);
                    if (next.length > match.length) {
                        // the match that starts one byte later is longer: this byte goes as it is
                        addLiteral(m_data[at]);
                        ++at;
                        match = next;
                        continue;
                    }
                    inserted = at + 2;
                }
                addMatch(match);
                for (size_t p = inserted; p < at + match.length; ++p) {
                    insert(p);
                }
                at += match.length;
            }
            match = lookAt(at, 0, maxChain);
        }
        writeBlock(m_size, true);
    }

private:
    struct Match {
        size_t length = 0;
        size_t distance = 0;
    };

    /// How many bytes at @p a and @p b are the same, up to @p limit.
    static size_t sameLength(const uint8_t *a, const uint8_t *b, size_t limit) noexcept
    {
        size_t length = 0;
        if constexpr (std::endian::native == std::endian::little) {
            while (length + 8 <= limit) {
                uint64_t x;
                uint64_t y;
                std::memcpy(&x, a + length, 8);
                std::memcpy(&y, b + length, 8);
                if (x != y) {
                    return length + static_cast<size_t>(std::countr_zero(x ^ y)) / 8u;
                }
                length += 8;
            }
        }
        while (length < limit && a[length] == b[length]) {
            ++length;
        }
        return length;
    }

    size_t hashAt(size_t at) const noexcept
    {
        const uint32_t three = uint32_t(m_data[at]) | uint32_t(m_data[at + 1]) << 8 | uint32_t(m_data[at + 2]) << 16;
        return (three * 0x9E3779B1u) >> (32 - HASH_BITS);
    }

    /// Remember that the three bytes at @p at start there.
    void insert(size_t at) noexcept
    {
        if (at + MIN_MATCH > m_size) {
            return;
        }
        const size_t hash = hashAt(at);
        const uint32_t before = m_head[hash];
        const uint32_t distance = before == 0 ? 0 : static_cast<uint32_t>(at + 1) - before;
        m_previous[at & WINDOW_MASK] = distance > MAX_DISTANCE ? uint16_t(0) : static_cast<uint16_t>(distance);
        m_head[hash] = static_cast<uint32_t>(at + 1);
    }

    /// The longest earlier copy of what starts at @p at, if it is longer than @p longerThan, looking
    /// at no more than @p maxChain earlier places; then remember @p at itself.
    Match lookAt(size_t at, size_t longerThan, int maxChain) noexcept
    {
        Match best;
        if (at + MIN_MATCH > m_size) {
            return best;
        }
        const size_t hash = hashAt(at);
        const size_t limit = m_size - at < size_t(MAX_MATCH) ? m_size - at : size_t(MAX_MATCH);
        const uint8_t *here = m_data + at;

        // The table keeps the low 32 bits of a position. In data of 4 GB and more a place may look
        // nearer than it is; a match is always compared byte by byte, so the result stays right.
        const uint32_t head = m_head[hash]; // position + 1
        size_t distance = head == 0 ? 0 : static_cast<uint32_t>(at + 1) - head;
        const size_t back = distance > MAX_DISTANCE ? 0 : distance;
        if (longerThan < limit) {
            size_t bestLength = longerThan;
            for (int chain = maxChain; chain > 0 && distance != 0 && distance <= MAX_DISTANCE; --chain) {
                const uint8_t *there = here - distance;
                // a longer match has the same byte where the best one so far ends
                if (there[bestLength] == here[bestLength] && there[0] == here[0]) {
                    const size_t length = sameLength(there, here, limit);
                    if (length > bestLength) {
                        bestLength = length;
                        best.length = length;
                        best.distance = distance;
                        if (length >= m_effort.niceLength || length == limit) {
                            break;
                        }
                    }
                }
                const size_t step = m_previous[(at - distance) & WINDOW_MASK];
                if (step == 0) {
                    break;
                }
                distance += step;
            }
            if (best.length < MIN_MATCH || (best.length == MIN_MATCH && best.distance > FAR_FOR_SHORTEST_MATCH)) {
                best = Match {};
            }
        }

        m_previous[at & WINDOW_MASK] = static_cast<uint16_t>(back);
        m_head[hash] = static_cast<uint32_t>(at + 1);
        return best;
    }

    void addLiteral(uint8_t byte)
    {
        m_tokens.push_back(byte);
        ++m_literalFrequency[byte];
    }

    void addMatch(const Match &match)
    {
        m_tokens.push_back(MATCH | static_cast<uint32_t>(match.length << 16) | static_cast<uint32_t>(match.distance - 1));
        ++m_literalFrequency[257u + LENGTH_SYMBOL[match.length]];
        ++m_distanceFrequency[distanceSymbol(match.distance)];
    }

    /// Size in bits of the tokens of the block written with these codes, the end symbol included.
    template <typename L, typename D>
    uint64_t costWith(const L &literals, const D &distances) const noexcept
    {
        uint64_t bits = 0;
        for (size_t symbol = 0; symbol < 286; ++symbol) {
            const uint64_t more = symbol >= 257 ? LENGTH_EXTRA[symbol - 257] : 0;
            bits += m_literalFrequency[symbol] * (literals.length[symbol] + more);
        }
        for (size_t symbol = 0; symbol < 30; ++symbol) {
            bits += m_distanceFrequency[symbol] * (uint64_t(distances.length[symbol]) + DISTANCE_EXTRA[symbol]);
        }
        return bits;
    }

    template <typename L, typename D>
    void writeTokens(BitWriter &out, const L &literals, const D &distances) const
    {
        for (const uint32_t token : m_tokens) {
            if ((token & MATCH) == 0) {
                out.put(literals.bits[token], literals.length[token]);
                continue;
            }
            const size_t length = (token >> 16) & 0x1FFu;
            const size_t distance = (token & 0xFFFFu) + 1u;
            const size_t lengthIndex = LENGTH_SYMBOL[length];
            out.put(literals.bits[257 + lengthIndex], literals.length[257 + lengthIndex]);
            out.put(static_cast<uint32_t>(length - LENGTH_BASE[lengthIndex]), LENGTH_EXTRA[lengthIndex]);
            const size_t distanceIndex = distanceSymbol(distance);
            out.put(distances.bits[distanceIndex], distances.length[distanceIndex]);
            out.put(static_cast<uint32_t>(distance - DISTANCE_BASE[distanceIndex]), DISTANCE_EXTRA[distanceIndex]);
        }
        out.put(literals.bits[END_OF_BLOCK], literals.length[END_OF_BLOCK]);
    }

    /// Write the tokens gathered so far, which stand for the data up to @p end, in the smallest of
    /// the three forms a block can have.
    void writeBlock(size_t end, bool last)
    {
        static const FixedCodes fixed;

        ++m_literalFrequency[END_OF_BLOCK];
        LiteralCode literals;
        DistanceCode distances;
        makeLengths(m_literalFrequency, MAX_BITS, literals.length);
        makeLengths(m_distanceFrequency, MAX_BITS, distances.length);
        makeCodes(literals);
        makeCodes(distances);
        DynamicHeader header;
        header.build(literals, distances);

        const size_t bytes = end - m_blockStart;
        const uint64_t storedBlocks = bytes == 0 ? 1 : (bytes + STORED_MAX - 1) / STORED_MAX;
        const uint64_t storedBits = storedBlocks * (3 + 7 + 32) + uint64_t(bytes) * 8; // 7: the most the alignment takes
        const uint64_t fixedBits = 3 + costWith(fixed.literals, fixed.distances);
        const uint64_t dynamicBits = 3 + header.bits + costWith(literals, distances);

        if (storedBits <= fixedBits && storedBits <= dynamicBits) {
            writeStored(m_out, m_data + m_blockStart, bytes, last);
        } else if (fixedBits <= dynamicBits) {
            m_out.put(last ? 1u : 0u, 1);
            m_out.put(1, 2);
            writeTokens(m_out, fixed.literals, fixed.distances);
        } else {
            m_out.put(last ? 1u : 0u, 1);
            m_out.put(2, 2);
            header.write(m_out);
            writeTokens(m_out, literals, distances);
        }
        if (last) {
            m_out.alignToByte();
        }

        m_tokens.clear();
        m_literalFrequency.fill(0);
        m_distanceFrequency.fill(0);
        m_blockStart = end;
    }

public:
    static void writeStored(BitWriter &out, const uint8_t *data, size_t size, bool last)
    {
        do {
            const size_t part = size > STORED_MAX ? STORED_MAX : size;
            out.put(last && part == size ? 1u : 0u, 1);
            out.put(0, 2);
            out.alignToByte();
            out.put(static_cast<uint32_t>(part), 16);
            out.put(static_cast<uint32_t>(part) ^ 0xFFFFu, 16);
            out.putBytes(data, part);
            data += part;
            size -= part;
        } while (size != 0);
    }

private:
    const uint8_t *m_data;
    size_t m_size;
    Effort m_effort;
    BitWriter m_out;
    std::vector<uint32_t> m_head;     ///< hash of three bytes -> last position with them, plus 1 (low 32 bits)
    std::vector<uint16_t> m_previous; ///< position in the window -> how far back the one before it is
    std::vector<uint32_t> m_tokens;
    std::array<uint32_t, LITERALS> m_literalFrequency {};
    std::array<uint32_t, 32> m_distanceFrequency {};
    size_t m_blockStart = 0;
};

} // namespace

std::vector<uint8_t> deflate(const void *data, size_t size, int level)
{
    const auto *bytes = static_cast<const uint8_t *>(data);
    level = level < 0 ? 0 : level > 9 ? 9 : level;

    std::vector<uint8_t> result;
    if (level == 0) {
        result.reserve(size + (size / STORED_MAX + 1) * 5);
        BitWriter out(result);
        Compressor::writeStored(out, bytes, size, true);
        return result;
    }
    result.reserve(size / 2 + 64);
    Compressor(bytes, size, EFFORT[static_cast<size_t>(level)], result).run();
    return result;
}

} // namespace psi::zip
