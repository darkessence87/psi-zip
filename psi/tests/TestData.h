#pragma once

#include <cstdint>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace psi::zip::test {

/// The same "random" bytes on every run and every machine.
class Random final
{
public:
    explicit Random(uint64_t seed) noexcept
        : m_state(seed * 2 + 1)
    {
    }

    uint32_t next() noexcept
    {
        m_state = m_state * 6364136223846793005ull + 1442695040888963407ull;
        return static_cast<uint32_t>(m_state >> 33);
    }

    /// A number below @p limit.
    size_t below(size_t limit) noexcept
    {
        return next() % limit;
    }

private:
    uint64_t m_state;
};

/// Bytes that do not compress.
inline std::vector<uint8_t> noise(size_t size, uint64_t seed)
{
    Random random(seed);
    std::vector<uint8_t> data(size);
    for (auto &byte : data) {
        byte = static_cast<uint8_t>(random.next());
    }
    return data;
}

/// Text of words that come again and again, like a table saved as XML.
inline std::vector<uint8_t> words(size_t size, uint64_t seed)
{
    static const char *const WORDS[] = {"<row r=\"",    "<c r=\"A",  "\" t=\"s\"><v>", "</v></c>", "</row>",
                                        "spans=\"1:9\"", "s=\"12\"", "0.25",          "1024",     "\n"};
    Random random(seed);
    std::vector<uint8_t> data;
    data.reserve(size + 16);
    while (data.size() < size) {
        const std::string word = WORDS[random.below(10)];
        data.insert(data.end(), word.begin(), word.end());
        if (random.below(4) == 0) {
            data.push_back(static_cast<uint8_t>('0' + random.below(10)));
        }
    }
    data.resize(size);
    return data;
}

/// Pieces of noise, of one repeated byte and of repeated earlier pieces, of every length.
inline std::vector<uint8_t> mixture(size_t size, uint64_t seed)
{
    Random random(seed);
    std::vector<uint8_t> data;
    data.reserve(size + 70000);
    while (data.size() < size) {
        const size_t kind = random.below(4);
        const size_t length = random.below(8) == 0 ? random.below(70000) : random.below(300);
        if (kind == 0) {
            for (size_t i = 0; i < length; ++i) {
                data.push_back(static_cast<uint8_t>(random.next()));
            }
        } else if (kind == 1) {
            data.insert(data.end(), length, static_cast<uint8_t>(random.next()));
        } else if (!data.empty()) {
            // a copy from up to 40000 bytes back: nearer and further than a match can reach
            const size_t back = 1 + random.below(data.size() < 40000 ? data.size() : 40000);
            for (size_t i = 0; i < length; ++i) {
                data.push_back(data[data.size() - back]);
            }
        }
    }
    data.resize(size);
    return data;
}

inline std::string readFile(const std::string &name)
{
    std::ifstream file(name, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
}

} // namespace psi::zip::test
