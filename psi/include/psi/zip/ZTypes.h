#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace psi::zip {

/**
 * @brief ZName is the name of a file in an archive: '/' between directories, no leading '/'.
 * A name that ends with '/' is a directory.
 *
 */
using ZName = std::string;

/**
 * @brief ZData is the content of a file
 *
 */
using ZData = std::vector<uint8_t>;

/**
 * @brief ZFile is one file of an archive
 *
 */
struct ZFile {
    ZName name;
    ZData data;
};

} // namespace psi::zip
