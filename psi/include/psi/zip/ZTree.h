#pragma once

#include "ZTypes.h"

#include <filesystem>
#include <map>
#include <optional>
#include <string_view>

namespace psi::zip {

class ZipParser;

/**
 * @brief ZTree represents zip archive in memory: its files with their content
 *
 * Limits (ZIP64 is not written): 65534 files, a file and the whole archive under 4 GB.
 */
class ZTree final
{
public:
    /**
     * @brief Construct a new ZTree object (an archive without files)
     *
     */
    ZTree() = default;

    ZTree(const ZTree &) = delete;
    ZTree operator=(const ZTree &) = delete;
    ZTree(ZTree &&) = default;
    ZTree &operator=(ZTree &&) = default;

    /**
     * @brief Tells whether the archive was read. A tree given by ZipParser for data that is not
     * a readable archive is not valid and has no files; error() tells why.
     *
     * @return true
     * @return false
     */
    bool isValid() const;

    /**
     * @brief Why the archive was not read, or why the last add() or saveToFile() failed
     *
     * @return const std::string&
     */
    const std::string &error() const;

    /**
     * @brief Gives access to the files in their order in the archive
     *
     * @return const std::vector<ZFile>&
     */
    const std::vector<ZFile> &files() const;

    /**
     * @brief Get the names of the files in their order in the archive
     *
     * @return std::vector<ZName>
     */
    std::vector<ZName> getNames() const;

    /**
     * @brief at
     *
     * @param name name
     * @return const ZData* content of the file, nullptr if there is no such file
     */
    const ZData *at(std::string_view name) const;

    /**
     * @brief get
     *
     * @param name name
     * @return std::optional<const ZData *>
     */
    std::optional<const ZData *> get(std::string_view name) const;

    /**
     * @brief Get the content of a file as string
     *
     * @param name name
     * @return std::string empty if there is no such file
     */
    std::string getString(std::string_view name) const;

    /**
     * @brief Add a file, or give a new content to the file with this name
     *
     * @param name name: not empty, no leading '/', at most 65535 bytes, UTF-8
     * @param data content
     * @return true
     * @return false the name is not accepted or a limit of the format would be passed; see error()
     */
    bool add(std::string_view name, ZData &&data);

    /**
     * @brief Add a file with text content
     *
     * @param name name
     * @param data content
     * @return true
     * @return false
     */
    bool add(std::string_view name, std::string_view data);

    /**
     * @brief Remove a file
     *
     * @param name name
     * @return true
     * @return false there is no such file
     */
    bool remove(std::string_view name);

    /**
     * @brief Represents as zip archive. The same files give the same bytes (the files carry the
     * date 1980-01-01).
     *
     * @param level 0 stores the content as it is, 1 is the fastest compression, 9 the smallest
     * @return std::string bytes of the archive; empty if it would be over 4 GB
     */
    std::string toString(int level = 6) const;

    /**
     * @brief saveToFile
     *
     * @param fName fName
     * @param level see toString()
     * @return true
     * @return false the file cannot be written; see error()
     */
    bool saveToFile(const std::string &fName, int level = 6);

    /**
     * @brief saveToFile
     *
     * @param fName fName
     * @param level see toString()
     * @return true
     * @return false
     */
    bool saveToFile(const std::wstring &fName, int level = 6);

private:
    bool fail(std::string text);
    bool saveToPath(const std::filesystem::path &path, int level);

private:
    std::vector<ZFile> m_files;
    std::map<ZName, size_t, std::less<>> m_index; ///< name -> place in m_files
    uint64_t m_total = 0;                         ///< content of all files, bytes
    std::string m_error;
    bool m_valid = true;

    friend class ZipParser;
};

} // namespace psi::zip
