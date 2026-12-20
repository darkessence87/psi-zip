#include "psi/test/TestHelper.h"
#include "psi/test/psi_mock.h"
#include "psi/test/psi_test.h"

#include "Crc32.h"
#include "Deflate.h"
#include "TestData.h"

#include <string>
#include <vector>

using namespace psi::zip;
using namespace psi::zip::test;
using namespace psi::test;

namespace {

using Bytes = std::vector<uint8_t>;

Bytes text(const std::string &value)
{
    return Bytes(value.begin(), value.end());
}

/// Compress and decompress; @return the size of the compressed data, 0 if the data did not come back.
size_t roundTrip(const Bytes &data, int level)
{
    const Bytes packed = deflate(data.data(), data.size(), level);
    Bytes back;
    if (inflate(packed.data(), packed.size(), back) != InflateResult::Ok || back != data) {
        return 0;
    }
    // with the exact size as the limit too
    if (inflate(packed.data(), packed.size(), back, data.size()) != InflateResult::Ok || back != data) {
        return 0;
    }
    return packed.size();
}

} // namespace

TEST(Crc32Tests, known_values)
{
    EXPECT_EQ(crc32(nullptr, 0), 0u);
    EXPECT_EQ(crc32("123456789", 9), 0xCBF43926u);
    EXPECT_EQ(crc32("a", 1), 0xE8B7BE43u);
    const std::string fox = "The quick brown fox jumps over the lazy dog";
    EXPECT_EQ(crc32(fox.data(), fox.size()), 0x414FA339u);
}

TEST(Crc32Tests, data_given_in_parts_gives_the_same_value)
{
    const Bytes data = noise(5000, 1);
    const uint32_t whole = crc32(data.data(), data.size());
    for (const size_t cut : {size_t(0), size_t(1), size_t(7), size_t(8), size_t(9), size_t(2500), size_t(4999), size_t(5000)}) {
        const uint32_t first = crc32(data.data(), cut);
        EXPECT_EQ(crc32(data.data() + cut, data.size() - cut, first), whole) << "cut at " << cut;
    }
    // every length up to a few steps of the eight-byte loop, against the plain bit by bit form
    for (size_t size = 0; size <= 40; ++size) {
        uint32_t c = 0xFFFFFFFFu;
        for (size_t i = 0; i < size; ++i) {
            c ^= data[i];
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1u) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            }
        }
        EXPECT_EQ(crc32(data.data(), size), ~c) << "size " << size;
    }
}

TEST(InflateTests, streams_made_by_zlib)
{
    Bytes out;

    // an empty block of the fixed code
    const Bytes empty = {0x03, 0x00};
    ASSERT_TRUE(inflate(empty.data(), empty.size(), out) == InflateResult::Ok);
    EXPECT_EQ(out.size(), 0u);

    // "hello" with the fixed code
    const Bytes hello = {0xcb, 0x48, 0xcd, 0xc9, 0xc9, 0x07, 0x00};
    ASSERT_TRUE(inflate(hello.data(), hello.size(), out) == InflateResult::Ok);
    EXPECT_EQ(std::string(out.begin(), out.end()), "hello");

    // a stored block
    const Bytes stored = {0x01, 0x03, 0x00, 0xfc, 0xff, 'a', 'b', 'c'};
    ASSERT_TRUE(inflate(stored.data(), stored.size(), out) == InflateResult::Ok);
    EXPECT_EQ(std::string(out.begin(), out.end()), "abc");

    // a match that overlaps itself: 'a' and then "repeat 9 from 1 back"
    const Bytes run = {0x4b, 0x4c, 0x84, 0x01, 0x00};
    ASSERT_TRUE(inflate(run.data(), run.size(), out) == InflateResult::Ok);
    EXPECT_EQ(std::string(out.begin(), out.end()), "aaaaaaaaaa");

    // bytes after the end of the stream are not looked at
    Bytes more = hello;
    more.insert(more.end(), {0xff, 0xff, 0xff});
    ASSERT_TRUE(inflate(more.data(), more.size(), out) == InflateResult::Ok);
    EXPECT_EQ(std::string(out.begin(), out.end()), "hello");
}

TEST(InflateTests, data_that_is_no_stream_is_refused)
{
    Bytes out;

    EXPECT_TRUE(inflate(nullptr, 0, out) == InflateResult::Truncated);

    const Bytes badType = {0x07, 0x00};
    EXPECT_TRUE(inflate(badType.data(), badType.size(), out) == InflateResult::Corrupt);

    // the length of a stored block does not match its inverted copy
    const Bytes badStored = {0x01, 0x03, 0x00, 0xfc, 0xfe, 'a', 'b', 'c'};
    EXPECT_TRUE(inflate(badStored.data(), badStored.size(), out) == InflateResult::Corrupt);

    // a stored block that tells of more bytes than there are
    const Bytes shortStored = {0x01, 0x05, 0x00, 0xfa, 0xff, 'a', 'b', 'c'};
    EXPECT_TRUE(inflate(shortStored.data(), shortStored.size(), out) == InflateResult::Truncated);

    // a match at the very start: there is nothing to repeat (fixed code: length 3, distance 1)
    const Bytes tooFar = {0x03, 0x02, 0x00};
    EXPECT_TRUE(inflate(tooFar.data(), tooFar.size(), out) == InflateResult::Corrupt);

    // a dynamic block that tells of more literal codes than exist (HLIT = 31)
    const Bytes badCounts = {0xfd, 0x00, 0x00, 0x00};
    EXPECT_TRUE(inflate(badCounts.data(), badCounts.size(), out) == InflateResult::Corrupt);
}

TEST(InflateTests, a_stream_cut_anywhere_is_refused)
{
    const Bytes data = words(20000, 3);
    for (const int level : {0, 1, 6}) {
        const Bytes packed = deflate(data.data(), data.size(), level);
        Bytes out;
        size_t refused = 0;
        for (size_t size = 0; size < packed.size(); ++size) {
            if (inflate(packed.data(), size, out) != InflateResult::Ok) {
                ++refused;
            }
            if (out.size() > data.size()) {
                break;
            }
        }
        EXPECT_EQ(refused, packed.size()) << "level " << level;
    }
}

TEST(InflateTests, the_limit_on_the_result_is_kept)
{
    // 1 MB of zeros is about 1 KB compressed
    const Bytes zeros(1 << 20, 0);
    const Bytes packed = deflate(zeros.data(), zeros.size(), 9);
    EXPECT_TRUE(packed.size() < 2000u);

    Bytes out;
    EXPECT_TRUE(inflate(packed.data(), packed.size(), out, zeros.size() - 1) == InflateResult::TooBig);
    EXPECT_TRUE(out.size() <= zeros.size() - 1);
    EXPECT_TRUE(inflate(packed.data(), packed.size(), out, 0) == InflateResult::TooBig);
    EXPECT_EQ(out.size(), 0u);
    EXPECT_TRUE(inflate(packed.data(), packed.size(), out, zeros.size()) == InflateResult::Ok);
    EXPECT_TRUE(out == zeros);

    // the same for stored blocks
    const Bytes stored = deflate(zeros.data(), zeros.size(), 0);
    EXPECT_TRUE(inflate(stored.data(), stored.size(), out, 100000) == InflateResult::TooBig);
    EXPECT_TRUE(out.size() <= 100000u);
}

TEST(InflateTests, damaged_and_random_data_never_reads_or_writes_outside)
{
    // Nothing is checked but the limit: the point is that the address sanitizer stays silent.
    const size_t limit = 1 << 18;
    Random random(7);
    Bytes out;

    const Bytes data = mixture(30000, 11);
    for (const int level : {1, 9}) {
        const Bytes packed = deflate(data.data(), data.size(), level);
        for (int i = 0; i < 4000; ++i) {
            Bytes damaged = packed;
            const size_t changes = 1 + random.below(3);
            for (size_t c = 0; c < changes; ++c) {
                // most damage near the start, where the codes are described
                const size_t at = random.below(2) == 0 ? random.below(damaged.size() < 200 ? damaged.size() : 200)
                                                       : random.below(damaged.size());
                damaged[at] = static_cast<uint8_t>(damaged[at] ^ (1u << random.below(8)));
            }
            inflate(damaged.data(), damaged.size(), out, limit);
            EXPECT_TRUE(out.size() <= limit);
        }
    }

    for (int i = 0; i < 20000; ++i) {
        Bytes garbage = noise(1 + random.below(300), 1000 + static_cast<uint64_t>(i));
        garbage[0] = static_cast<uint8_t>((garbage[0] & 0xF8u) | (random.below(2) == 0 ? 4u : 2u) | (i & 1u)); // dynamic or fixed
        inflate(garbage.data(), garbage.size(), out, limit);
        EXPECT_TRUE(out.size() <= limit);
    }
}

TEST(DeflateTests, small_inputs_come_back_at_every_level)
{
    std::vector<Bytes> inputs = {
        {},
        {0},
        {'a'},
        text("ab"),
        text("abc"),
        text("aaa"),
        text("aaaa"),
        text("abcabcabcabcabcabc"),
        text("hello, hello, hello!"),
        Bytes(258, 'x'),
        Bytes(259, 'x'),
        Bytes(260, 'x'),
        Bytes(1000, 0),
    };
    Bytes all(256);
    for (size_t i = 0; i < all.size(); ++i) {
        all[i] = static_cast<uint8_t>(i);
    }
    inputs.push_back(all);

    for (size_t i = 0; i < inputs.size(); ++i) {
        for (int level = 0; level <= 9; ++level) {
            EXPECT_TRUE(roundTrip(inputs[i], level) != 0) << "input " << i << " level " << level;
        }
    }
    // levels outside 0..9 are taken as the nearest
    EXPECT_TRUE(roundTrip(inputs[8], -5) != 0);
    EXPECT_TRUE(roundTrip(inputs[8], 100) != 0);

    // an empty input is the two bytes every other implementation gives
    const Bytes nothing = deflate(nullptr, 0, 6);
    EXPECT_TRUE(nothing == Bytes({0x03, 0x00}));
}

TEST(DeflateTests, every_length_around_the_block_and_window_borders_comes_back)
{
    // stored blocks hold 65535 bytes; a match reaches 32768 back
    const Bytes source = mixture(140000, 21);
    for (const size_t size : {size_t(32767), size_t(32768), size_t(32769), size_t(65534), size_t(65535), size_t(65536),
                              size_t(65537), size_t(131070), size_t(131071), size_t(140000)}) {
        const Bytes data(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(size));
        for (const int level : {0, 1, 4, 6, 9}) {
            EXPECT_TRUE(roundTrip(data, level) != 0) << "size " << size << " level " << level;
        }
    }
    for (size_t size = 0; size < 600; ++size) {
        const Bytes data(source.begin(), source.begin() + static_cast<std::ptrdiff_t>(size));
        EXPECT_TRUE(roundTrip(data, 6) != 0) << "size " << size;
    }
}

TEST(DeflateTests, different_kinds_of_data_come_back_and_shrink_as_expected)
{
    for (uint64_t seed = 1; seed <= 6; ++seed) {
        const Bytes random = noise(100000 + seed * 977, seed);
        const Bytes table = words(300000 + seed * 1311, seed);
        const Bytes mixed = mixture(400000 + seed * 513, seed);
        for (const int level : {1, 3, 6, 9}) {
            const size_t randomSize = roundTrip(random, level);
            const size_t tableSize = roundTrip(table, level);
            const size_t mixedSize = roundTrip(mixed, level);
            EXPECT_TRUE(randomSize != 0) << "seed " << seed << " level " << level;
            EXPECT_TRUE(tableSize != 0) << "seed " << seed << " level " << level;
            EXPECT_TRUE(mixedSize != 0) << "seed " << seed << " level " << level;
            // what does not compress grows by the block headers only; the table text shrinks well
            EXPECT_TRUE(randomSize <= random.size() + 5 * (random.size() / 65535 + 1) + 8);
            EXPECT_TRUE(tableSize < table.size() / 4) << "seed " << seed << " level " << level << ": " << tableSize;
        }
    }
}

TEST(DeflateTests, a_higher_level_does_not_give_a_larger_result_on_text)
{
    const Bytes table = words(500000, 42);
    const size_t fast = roundTrip(table, 1);
    const size_t normal = roundTrip(table, 6);
    const size_t best = roundTrip(table, 9);
    EXPECT_TRUE(fast != 0 && normal != 0 && best != 0);
    EXPECT_TRUE(normal <= fast) << fast << " -> " << normal;
    EXPECT_TRUE(best <= normal) << normal << " -> " << best;
}

TEST(DeflateTests, more_literals_and_matches_than_one_block_holds)
{
    // noise gives one literal per byte: several blocks of 65536 literals
    EXPECT_TRUE(roundTrip(noise(300000, 5), 6) != 0);
    // 8 MB of one byte: every match is the longest possible
    EXPECT_TRUE(roundTrip(Bytes(8u << 20, 0x55), 6) != 0);
    // symbols with very different frequencies: the longest codes must stay within 15 bits
    Bytes skewed;
    size_t count = 1;
    for (int symbol = 0; symbol < 40; ++symbol) {
        skewed.insert(skewed.end(), count > 60000 ? 60000 : count, static_cast<uint8_t>(symbol * 5));
        count += count / 2 + 1;
    }
    Random random(9);
    for (size_t i = skewed.size(); i > 1; --i) {
        std::swap(skewed[i - 1], skewed[random.below(i)]);
    }
    for (const int level : {1, 6, 9}) {
        EXPECT_TRUE(roundTrip(skewed, level) != 0) << "level " << level;
    }
}

TEST(DeflateTests, data_that_repeats_with_every_period_comes_back)
{
    // a match that reaches into itself is copied in growing pieces: every distance from 1 up and
    // lengths on both sides of it
    Random random(11);
    for (size_t period = 1; period <= 70; ++period) {
        Bytes pattern(period);
        for (auto &byte : pattern) {
            byte = static_cast<uint8_t>(random.next());
        }
        for (const size_t size : {period + 1, period + 3, 2 * period, 2 * period + 1, 3 * period + 2, size_t(259), size_t(1000), size_t(70000)}) {
            Bytes data(size);
            for (size_t i = 0; i < size; ++i) {
                data[i] = pattern[i % period];
            }
            for (const int level : {1, 6, 9}) {
                EXPECT_TRUE(roundTrip(data, level) != 0) << "period " << period << ", size " << size << ", level " << level;
            }
        }
    }
    // long equal runs between other data, where a look at the next position starts past the best match
    Bytes mixed;
    for (int part = 0; part < 300; ++part) {
        const size_t run = 1 + random.below(600);
        const auto value = static_cast<uint8_t>(random.next());
        mixed.insert(mixed.end(), run, value);
        for (size_t i = random.below(40); i > 0; --i) {
            mixed.push_back(static_cast<uint8_t>(random.next()));
        }
    }
    for (int level = 0; level <= 9; ++level) {
        EXPECT_TRUE(roundTrip(mixed, level) != 0) << "level " << level;
    }
}
