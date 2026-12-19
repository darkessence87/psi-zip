#include "psi/zip/ZipParser.h"

#include <iostream>

using namespace psi::zip;

int main()
{
    // build an archive and save it
    ZTree tree;
    tree.add("readme.txt", "hello from psi-zip\n");
    tree.add("data/numbers.csv", "1;2;3\n4;5;6\n");
    if (!tree.saveToFile("example.zip")) {
        std::cout << "cannot save: " << tree.error() << std::endl;
        return 1;
    }

    // read it back
    const ZTree loaded = ZipParser::loadFromFile("example.zip");
    if (!loaded.isValid()) {
        std::cout << "cannot read: " << loaded.error() << std::endl;
        return 1;
    }
    for (const auto &file : loaded.files()) {
        std::cout << file.name << ": " << file.data.size() << " bytes" << std::endl;
    }
    std::cout << loaded.getString("readme.txt");
    return 0;
}
