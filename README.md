# Description

Reads and writes ZIP archives in memory. No third-party code: Deflate (RFC 1951) and CRC-32 are implemented here.

- [*ZipParser*](https://github.com/darkessence87/psi-zip/blob/master/psi/include/psi/zip/ZipParser.h) — Entry point. Reads an archive from a file or from bytes into a `ZTree`. The data is not trusted: whatever the bytes are, the call returns; for data that is not a readable archive the tree is not valid and tells why.
- [*ZTree*](https://github.com/darkessence87/psi-zip/blob/master/psi/include/psi/zip/ZTree.h) — The archive in memory: its files with their content. Access: `files`, `getNames`, `at`, `get`, `getString`. Change: `add`, `remove`. Write: `toString` (the bytes of the archive), `saveToFile`.
- [*ZName*](https://github.com/darkessence87/psi-zip/blob/master/psi/include/psi/zip/ZTypes.h) — `std::string` name of a file in the archive, `/` between directories.
- [*ZData*](https://github.com/darkessence87/psi-zip/blob/master/psi/include/psi/zip/ZTypes.h) — `std::vector<uint8_t>` content of a file.
- [*ZFile*](https://github.com/darkessence87/psi-zip/blob/master/psi/include/psi/zip/ZTypes.h) — A name with its content.

# What is supported

| | |
|---|---|
| Read | content stored as it is or compressed with Deflate; every file is checked against its size and CRC-32 |
| Written | Deflate at levels 1 - 9, or stored (level 0, and whenever compression does not make a file smaller); the same files always give the same bytes |
| Refused with a reason in `ZTree::error()` | encrypted content, other compression methods, ZIP64 (4 GB or more, 65535 files or more), archives in several parts, archives whose content is over 1 GB in all |

Limits when writing (ZIP64 is not written): 65534 files, a file and the whole archive under 4 GB. `add` and `toString` / `saveToFile` refuse what does not fit.

Things to know:
- The whole archive and the content of all its files are held in memory.
- Names are given as they are stored. A name read from an archive may be anything, `../x` included: check it before using it as a path on a disk.
- When an archive holds a name twice, the later file replaces the earlier one.

Archives are exchanged with .NET `System.IO.Compression`, Info-ZIP `zip` / `unzip` and Python `zipfile` in both directions.

# Usage

```cpp
#include "psi/zip/ZipParser.h"

#include <iostream>

using namespace psi::zip;

ZTree tree;
tree.add("readme.txt", "hello\n");
tree.add("data/numbers.bin", ZData {1, 2, 3});
tree.saveToFile("example.zip");

const ZTree loaded = ZipParser::loadFromFile("example.zip");
if (!loaded.isValid()) {
    std::cout << loaded.error() << std::endl;
}
for (const auto &file : loaded.files()) {
    std::cout << file.name << ": " << file.data.size() << " bytes" << std::endl;
}
std::string text = loaded.getString("readme.txt");
```

# Usage examples
* [1 Zip examples](https://github.com/darkessence87/psi-zip/blob/master/psi/examples/1_ZipExamples.cpp)
