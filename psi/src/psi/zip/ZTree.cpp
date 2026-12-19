#include "psi/zip/ZTree.h"

#include <filesystem>
#include <fstream>

#include "Crc32.h"
#include "Deflate.h"
#include "ZipFormat.h"

namespace psi::zip {

namespace {

using namespace detail;

bool isAscii(const std::string &text) noexcept
{
    for (const char c : text) {
        if (static_cast<unsigned char>(c) >= 0x80u) {
            return false;
        }
    }
    return true;
}

bool isDirectory(const std::string &name) noexcept
{
    return !name.empty() && name.back() == '/';
}

} // namespace

bool ZTree::fail(std::string text)
{
    m_error = std::move(text);
    return false;
}

bool ZTree::isValid() const
{
    return m_valid;
}

const std::string &ZTree::error() const
{
    return m_error;
}

const std::vector<ZFile> &ZTree::files() const
{
    return m_files;
}

std::vector<ZName> ZTree::getNames() const
{
    std::vector<ZName> names;
    names.reserve(m_files.size());
    for (const auto &file : m_files) {
        names.push_back(file.name);
    }
    return names;
}

const ZData *ZTree::at(std::string_view name) const
{
    const auto itr = m_index.find(name);
    return itr == m_index.end() ? nullptr : &m_files[itr->second].data;
}

std::optional<const ZData *> ZTree::get(std::string_view name) const
{
    const ZData *data = at(name);
    return data == nullptr ? std::nullopt : std::optional<const ZData *>(data);
}

std::string ZTree::getString(std::string_view name) const
{
    const ZData *data = at(name);
    return data == nullptr ? std::string() : std::string(data->begin(), data->end());
}

bool ZTree::add(std::string_view name, ZData &&data)
{
    if (name.empty() || name.front() == '/') {
        return fail("the name of a file may not be empty or start with '/'");
    }
    if (name.size() > MAX_NAME) {
        return fail("the name of a file may not be longer than 65535 bytes");
    }
    if (data.size() > MAX_32 - 1) {
        return fail("a file may not be 4 GB or larger");
    }
    if (name.back() == '/' && !data.empty()) {
        return fail("a directory has no content");
    }

    const auto known = m_index.find(name);
    if (known != m_index.end()) {
        ZData &old = m_files[known->second].data;
        m_total -= old.size();
        m_total += data.size();
        old = std::move(data);
        return true;
    }
    if (m_files.size() >= MAX_FILES - 1) {
        return fail("an archive may not have more than 65534 files");
    }
    m_total += data.size();
    m_index.emplace(ZName(name), m_files.size());
    m_files.push_back({ZName(name), std::move(data)});
    return true;
}

bool ZTree::add(std::string_view name, std::string_view data)
{
    return add(name, ZData(data.begin(), data.end()));
}

bool ZTree::remove(std::string_view name)
{
    const auto known = m_index.find(name);
    if (known == m_index.end()) {
        return false;
    }
    const size_t place = known->second;
    m_total -= m_files[place].data.size();
    m_files.erase(m_files.begin() + static_cast<std::ptrdiff_t>(place));
    m_index.erase(known);
    for (auto &[key, value] : m_index) {
        if (value > place) {
            --value;
        }
    }
    return true;
}

std::string ZTree::toString(int level) const
{
    struct Record {
        uint32_t crc;
        uint32_t packedSize;
        uint32_t contentSize;
        uint32_t localStart;
        uint16_t method;
        uint16_t flags;
    };
    std::vector<Record> records;
    records.reserve(m_files.size());

    std::string out;
    out.reserve(m_total / 2 + m_files.size() * 128 + END_RECORD_SIZE);

    const auto putHead = [&](const ZFile &file, const Record &record) {
        put16(out, record.flags);
        put16(out, record.method);
        put16(out, 0); // time 00:00:00
        put16(out, DOS_DATE);
        put32(out, record.crc);
        put32(out, record.packedSize);
        put32(out, record.contentSize);
        put16(out, static_cast<uint32_t>(file.name.size()));
        put16(out, 0); // no extra field
    };

    for (const auto &file : m_files) {
        ZData packed;
        const bool compress = level > 0 && !file.data.empty();
        if (compress) {
            packed = deflate(file.data.data(), file.data.size(), level);
        }
        const bool usePacked = compress && packed.size() < file.data.size();
        const ZData &body = usePacked ? packed : file.data;

        if (out.size() > MAX_32 - 1) {
            return {};
        }
        Record record {};
        record.crc = crc32(file.data.data(), file.data.size());
        record.packedSize = static_cast<uint32_t>(body.size());
        record.contentSize = static_cast<uint32_t>(file.data.size());
        record.localStart = static_cast<uint32_t>(out.size());
        record.method = usePacked ? METHOD_DEFLATE : METHOD_STORED;
        record.flags = isAscii(file.name) ? uint16_t(0) : FLAG_UTF8;
        records.push_back(record);

        put32(out, LOCAL_HEADER);
        put16(out, VERSION);
        putHead(file, record);
        out.append(file.name);
        out.append(reinterpret_cast<const char *>(body.data()), body.size());
    }

    const size_t directoryStart = out.size();
    for (size_t i = 0; i < m_files.size(); ++i) {
        const ZFile &file = m_files[i];
        put32(out, CENTRAL_HEADER);
        put16(out, VERSION); // made by: 2.0, MS-DOS attributes
        put16(out, VERSION);
        putHead(file, records[i]);
        put16(out, 0); // no comment
        put16(out, 0); // part of the archive the file starts in
        put16(out, 0); // internal attributes
        put32(out, isDirectory(file.name) ? ATTR_DIRECTORY : 0u);
        put32(out, records[i].localStart);
        out.append(file.name);
    }
    const size_t directorySize = out.size() - directoryStart;
    if (directoryStart > MAX_32 - 1 || directorySize > MAX_32 - 1) {
        return {};
    }

    put32(out, END_RECORD);
    put16(out, 0);
    put16(out, 0);
    put16(out, static_cast<uint32_t>(m_files.size()));
    put16(out, static_cast<uint32_t>(m_files.size()));
    put32(out, static_cast<uint32_t>(directorySize));
    put32(out, static_cast<uint32_t>(directoryStart));
    put16(out, 0); // no comment
    return out;
}

bool ZTree::saveToFile(const std::string &fName, int level)
{
    return saveToPath(std::filesystem::path(fName), level);
}

bool ZTree::saveToFile(const std::wstring &fName, int level)
{
    return saveToPath(std::filesystem::path(fName), level);
}

bool ZTree::saveToPath(const std::filesystem::path &path, int level)
{
    const std::string bytes = toString(level);
    if (bytes.empty()) {
        return fail("the archive would be over 4 GB");
    }
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    if (!file.is_open()) {
        return fail("cannot open the file for writing");
    }
    file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    file.close();
    if (file.fail()) {
        return fail("cannot write the file");
    }
    return true;
}

} // namespace psi::zip
