#include "psi/zip/ZipParser.h"

#include <filesystem>
#include <fstream>

#include "Crc32.h"
#include "Deflate.h"
#include "ZipFormat.h"

#pragma clang diagnostic ignored "-Wunsafe-buffer-usage"

namespace psi::zip {

namespace {

using namespace detail;

/// The content of all files of one archive may not be larger than this.
constexpr uint64_t MAX_CONTENT = uint64_t(1) << 30;

/// Where the last record of the archive starts, or @p size if there is none.
size_t findEndRecord(const uint8_t *data, size_t size) noexcept
{
    if (size < END_RECORD_SIZE) {
        return size;
    }
    // the record is followed only by its comment, whose length it tells
    const size_t last = size - END_RECORD_SIZE;
    const size_t first = last > MAX_COMMENT ? last - MAX_COMMENT : 0;
    for (size_t at = last + 1; at-- > first;) {
        if (get32(data + at) == END_RECORD && get16(data + at + 20) == last - at) {
            return at;
        }
    }
    return size;
}

} // namespace

ZTree ZipParser::failed(std::string text)
{
    ZTree tree;
    tree.m_valid = false;
    tree.m_error = std::move(text);
    return tree;
}

ZTree ZipParser::loadFromPath(const auto &path)
{
    std::ifstream file(std::filesystem::path(path), std::ios::binary);
    if (!file.is_open()) {
        return failed("cannot open the file");
    }
    std::string bytes;
    file.seekg(0, std::ios::end);
    const auto size = file.tellg();
    if (size < 0) {
        return failed("cannot read the file");
    }
    file.seekg(0, std::ios::beg);
    bytes.resize(static_cast<size_t>(size));
    file.read(bytes.data(), size);
    if (file.gcount() != size) {
        return failed("cannot read the file");
    }
    return loadFromString(bytes);
}

ZTree ZipParser::loadFromFile(const std::string &fName)
{
    return loadFromPath(fName);
}

ZTree ZipParser::loadFromFile(const std::wstring &fName)
{
    return loadFromPath(fName);
}

ZTree ZipParser::loadFromString(const std::string &str)
{
    return parse(reinterpret_cast<const uint8_t *>(str.data()), str.size());
}

ZTree ZipParser::parse(const uint8_t *data, size_t size)
{
    const size_t end = findEndRecord(data, size);
    if (end == size) {
        return failed("not a zip archive: no end record");
    }
    const uint8_t *record = data + end;
    const uint16_t disk = get16(record + 4);
    const uint16_t directoryDisk = get16(record + 6);
    const uint16_t countHere = get16(record + 8);
    const uint16_t count = get16(record + 10);
    const uint32_t directorySize = get32(record + 12);
    const uint32_t directoryStart = get32(record + 16);

    if (count == 0xFFFFu || directorySize == MAX_32 || directoryStart == MAX_32
        || (end >= 20 && get32(record - 20) == ZIP64_LOCATOR)) {
        return failed("ZIP64 archives are not supported");
    }
    if (disk != 0 || directoryDisk != 0 || countHere != count) {
        return failed("archives in several parts are not supported");
    }
    if (directoryStart > end || directorySize > end - directoryStart) {
        return failed("corrupt archive: the table of contents is outside the data");
    }

    ZTree tree;
    tree.m_files.reserve(count);
    uint64_t total = 0;
    size_t at = directoryStart;
    const size_t directoryEnd = size_t(directoryStart) + directorySize;

    for (uint16_t i = 0; i < count; ++i) {
        if (directoryEnd - at < CENTRAL_HEADER_SIZE || get32(data + at) != CENTRAL_HEADER) {
            return failed("corrupt archive: bad entry in the table of contents");
        }
        const uint8_t *entry = data + at;
        const uint16_t flags = get16(entry + 8);
        const uint16_t method = get16(entry + 10);
        const uint32_t crc = get32(entry + 16);
        const uint32_t packedSize = get32(entry + 20);
        const uint32_t contentSize = get32(entry + 24);
        const size_t nameSize = get16(entry + 28);
        const size_t extraSize = get16(entry + 30);
        const size_t commentSize = get16(entry + 32);
        const uint32_t localStart = get32(entry + 42);

        if (directoryEnd - at - CENTRAL_HEADER_SIZE < nameSize + extraSize + commentSize) {
            return failed("corrupt archive: bad entry in the table of contents");
        }
        std::string name(reinterpret_cast<const char *>(entry + CENTRAL_HEADER_SIZE), nameSize);
        at += CENTRAL_HEADER_SIZE + nameSize + extraSize + commentSize;

        if (name.empty()) {
            return failed("corrupt archive: a file without a name");
        }
        if (packedSize == MAX_32 || contentSize == MAX_32 || localStart == MAX_32) {
            return failed("ZIP64 archives are not supported");
        }
        if ((flags & FLAG_ENCRYPTED) != 0) {
            return failed("encrypted archives are not supported: " + name);
        }
        if (method != METHOD_STORED && method != METHOD_DEFLATE) {
            return failed("compression method " + std::to_string(method) + " is not supported: " + name);
        }

        // the content follows the file's own header, which repeats the name
        if (localStart > end || end - localStart < LOCAL_HEADER_SIZE || get32(data + localStart) != LOCAL_HEADER) {
            return failed("corrupt archive: no header of the file " + name);
        }
        const size_t contentStart = size_t(localStart) + LOCAL_HEADER_SIZE + get16(data + localStart + 26)
                                    + get16(data + localStart + 28);
        if (contentStart > end || end - contentStart < packedSize) {
            return failed("corrupt archive: the content is outside the data: " + name);
        }

        total += contentSize;
        if (total > MAX_CONTENT) {
            return failed("the content of the archive is over 1 GB");
        }

        ZData content;
        if (method == METHOD_STORED) {
            if (packedSize != contentSize) {
                return failed("corrupt archive: wrong size of the file " + name);
            }
            content.assign(data + contentStart, data + contentStart + contentSize);
        } else {
            const InflateResult result = inflate(data + contentStart, packedSize, content, contentSize);
            if (result != InflateResult::Ok || content.size() != contentSize) {
                return failed("corrupt archive: cannot decompress the file " + name);
            }
        }
        if (crc32(content.data(), content.size()) != crc) {
            return failed("corrupt archive: wrong checksum of the file " + name);
        }

        // a name met again replaces the earlier file, as unpacking to a disk would
        const auto known = tree.m_index.find(name);
        if (known != tree.m_index.end()) {
            ZData &old = tree.m_files[known->second].data;
            tree.m_total -= old.size();
            tree.m_total += content.size();
            old = std::move(content);
        } else {
            tree.m_total += content.size();
            tree.m_index.emplace(name, tree.m_files.size());
            tree.m_files.push_back({std::move(name), std::move(content)});
        }
    }
    return tree;
}

} // namespace psi::zip
