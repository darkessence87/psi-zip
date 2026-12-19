#pragma once

#include "ZTree.h"

namespace psi::zip {

/**
 * @brief ZipParser reads zip archives.
 *
 * The data is not trusted: whatever the bytes are, a call returns a tree. When the data is not
 * a readable archive, the tree is not valid (ZTree::isValid()) and ZTree::error() tells why.
 * Every file is checked against its size and CRC-32.
 *
 * Read: content stored as it is or compressed with Deflate.
 * Refused: encrypted content, other compression methods, ZIP64 (4 GB or more, 65535 files
 * or more), archives in several parts, archives whose content is over 1 GB in all.
 */
class ZipParser
{
public:
    /**
     * @brief loadFromFile
     *
     * @param fName fName
     * @return ZTree
     */
    static ZTree loadFromFile(const std::string &fName);

    /**
     * @brief loadFromFile
     *
     * @param fName fName
     * @return ZTree
     */
    static ZTree loadFromFile(const std::wstring &fName);

    /**
     * @brief loadFromString
     *
     * @param str bytes of the archive
     * @return ZTree
     */
    static ZTree loadFromString(const std::string &str);

private:
    static ZTree parse(const uint8_t *data, size_t size);
    static ZTree loadFromPath(const auto &path);
    static ZTree failed(std::string text);
};

} // namespace psi::zip
