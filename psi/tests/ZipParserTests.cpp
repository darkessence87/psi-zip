#include "psi/test/TestHelper.h"
#include "psi/test/psi_mock.h"
#include "psi/test/psi_test.h"

#include "psi/zip/ZipParser.h"

#include "TestData.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace psi::zip;
using namespace psi::zip::test;
using namespace psi::test;

namespace {

/// The files of test.xlsx in the order of its table of contents; test/ holds them unpacked.
const std::vector<std::string> XLSX_FILES = {
    "xl/drawings/drawing1.xml",
    "xl/drawings/drawing2.xml",
    "xl/drawings/drawing3.xml",
    "xl/worksheets/sheet1.xml",
    "xl/worksheets/_rels/sheet1.xml.rels",
    "xl/worksheets/sheet2.xml",
    "xl/worksheets/_rels/sheet2.xml.rels",
    "xl/worksheets/sheet3.xml",
    "xl/worksheets/_rels/sheet3.xml.rels",
    "xl/theme/theme1.xml",
    "xl/sharedStrings.xml",
    "xl/styles.xml",
    "xl/workbook.xml",
    "xl/_rels/workbook.xml.rels",
    "_rels/.rels",
    "[Content_Types].xml",
};

uint16_t get16(const std::string &bytes, size_t at)
{
    return static_cast<uint16_t>(static_cast<uint8_t>(bytes[at]) | static_cast<uint8_t>(bytes[at + 1]) << 8);
}

uint32_t get32(const std::string &bytes, size_t at)
{
    return uint32_t(get16(bytes, at)) | uint32_t(get16(bytes, at + 2)) << 16;
}

/// Where the table of contents of an archive without a comment starts.
size_t directoryOf(const std::string &archive)
{
    return get32(archive, archive.size() - 22 + 16);
}

/// An archive with files of several kinds.
ZTree sample()
{
    ZTree tree;
    tree.add("mimetype", "application/test");
    tree.add("empty.txt", "");
    tree.add("dir/", "");
    tree.add("dir/table.xml", words(50000, 1));
    tree.add("dir/noise.bin", noise(20000, 2));
    tree.add("dir/sub/mixture.bin", mixture(200000, 3));
    tree.add("\xD0\xBF\xD1\x80\xD0\xB8\xD0\xB2\xD0\xB5\xD1\x82.txt", "utf-8 name");
    return tree;
}

bool sameFiles(const ZTree &a, const ZTree &b)
{
    if (a.files().size() != b.files().size()) {
        return false;
    }
    for (size_t i = 0; i < a.files().size(); ++i) {
        if (a.files()[i].name != b.files()[i].name || a.files()[i].data != b.files()[i].data) {
            return false;
        }
    }
    return true;
}

} // namespace

TEST(ZipParserTests, an_archive_saved_by_excel_is_read)
{
    const ZTree tree = ZipParser::loadFromFile("test.xlsx");
    ASSERT_TRUE(tree.isValid()) << tree.error();
    EXPECT_EQ(tree.error(), "");
    ASSERT_EQ(tree.files().size(), XLSX_FILES.size());
    EXPECT_TRUE(tree.getNames() == XLSX_FILES);

    for (const auto &name : XLSX_FILES) {
        const std::string expected = readFile("test/" + name);
        ASSERT_TRUE(!expected.empty()) << name;
        EXPECT_TRUE(tree.getString(name) == expected) << name;
    }

    const ZTree wide = ZipParser::loadFromFile(std::wstring(L"test.xlsx"));
    ASSERT_TRUE(wide.isValid());
    EXPECT_TRUE(sameFiles(tree, wide));

    const ZTree fromString = ZipParser::loadFromString(readFile("test.xlsx"));
    ASSERT_TRUE(fromString.isValid());
    EXPECT_TRUE(sameFiles(tree, fromString));
}

TEST(ZipParserTests, what_is_no_archive_gives_a_tree_that_is_not_valid)
{
    const ZTree missing = ZipParser::loadFromFile("no_such_file.zip");
    EXPECT_FALSE(missing.isValid());
    EXPECT_EQ(missing.error(), "cannot open the file");
    EXPECT_EQ(missing.files().size(), 0u);

    for (const std::string &bytes : {std::string(), std::string("PK"), std::string(21, '\0'), std::string(22, '\0'),
                                     std::string(100000, 'x'), readFile("test/xl/workbook.xml")}) {
        const ZTree tree = ZipParser::loadFromString(bytes);
        EXPECT_FALSE(tree.isValid());
        EXPECT_EQ(tree.error(), "not a zip archive: no end record");
        EXPECT_EQ(tree.files().size(), 0u);
    }
}

TEST(ZTreeTests, a_new_tree_is_an_empty_valid_archive)
{
    ZTree tree;
    EXPECT_TRUE(tree.isValid());
    EXPECT_EQ(tree.files().size(), 0u);
    EXPECT_TRUE(tree.at("a") == nullptr);
    EXPECT_FALSE(tree.get("a").has_value());
    EXPECT_EQ(tree.getString("a"), "");

    const std::string bytes = tree.toString();
    EXPECT_EQ(bytes.size(), 22u); // the end record alone
    const ZTree back = ZipParser::loadFromString(bytes);
    EXPECT_TRUE(back.isValid()) << back.error();
    EXPECT_EQ(back.files().size(), 0u);
}

TEST(ZTreeTests, files_are_added_replaced_and_removed)
{
    ZTree tree;
    EXPECT_TRUE(tree.add("a.txt", "one"));
    EXPECT_TRUE(tree.add("b/c.bin", ZData {1, 2, 3}));
    EXPECT_TRUE(tree.add("d.txt", "four"));
    EXPECT_TRUE(tree.getNames() == std::vector<ZName>({"a.txt", "b/c.bin", "d.txt"}));
    EXPECT_EQ(tree.getString("a.txt"), "one");
    ASSERT_TRUE(tree.at("b/c.bin") != nullptr);
    EXPECT_TRUE(*tree.at("b/c.bin") == ZData({1, 2, 3}));
    ASSERT_TRUE(tree.get("d.txt").has_value());
    EXPECT_TRUE(*tree.get("d.txt") == tree.at("d.txt"));

    // the same name again: a new content at the same place
    EXPECT_TRUE(tree.add("a.txt", "another"));
    EXPECT_EQ(tree.files().size(), 3u);
    EXPECT_EQ(tree.files()[0].name, "a.txt");
    EXPECT_EQ(tree.getString("a.txt"), "another");

    EXPECT_FALSE(tree.remove("missing"));
    EXPECT_TRUE(tree.remove("a.txt"));
    EXPECT_TRUE(tree.getNames() == std::vector<ZName>({"b/c.bin", "d.txt"}));
    EXPECT_TRUE(tree.at("a.txt") == nullptr);
    EXPECT_EQ(tree.getString("d.txt"), "four");
    EXPECT_TRUE(tree.add("e.txt", "five"));
    EXPECT_EQ(tree.getString("e.txt"), "five");
    EXPECT_EQ(tree.getString("b/c.bin"), std::string("\x01\x02\x03"));
}

TEST(ZTreeTests, names_that_an_archive_cannot_hold_are_refused)
{
    ZTree tree;
    EXPECT_FALSE(tree.add("", "x"));
    EXPECT_EQ(tree.error(), "the name of a file may not be empty or start with '/'");
    EXPECT_FALSE(tree.add("/abs.txt", "x"));
    EXPECT_FALSE(tree.add(std::string(65536, 'n'), "x"));
    EXPECT_EQ(tree.error(), "the name of a file may not be longer than 65535 bytes");
    EXPECT_FALSE(tree.add("dir/", "content"));
    EXPECT_EQ(tree.error(), "a directory has no content");
    EXPECT_EQ(tree.files().size(), 0u);
    EXPECT_TRUE(tree.isValid());

    EXPECT_TRUE(tree.add(std::string(65535, 'n'), "x"));
    const ZTree back = ZipParser::loadFromString(tree.toString());
    ASSERT_TRUE(back.isValid()) << back.error();
    EXPECT_TRUE(sameFiles(tree, back));
}

TEST(ZTreeTests, an_archive_that_was_written_is_read_back_at_every_level)
{
    const ZTree tree = sample();
    ASSERT_EQ(tree.files().size(), 7u);

    size_t stored = 0;
    size_t previous = 0;
    for (int level = 0; level <= 9; ++level) {
        const std::string bytes = tree.toString(level);
        ASSERT_TRUE(!bytes.empty());
        const ZTree back = ZipParser::loadFromString(bytes);
        ASSERT_TRUE(back.isValid()) << "level " << level << ": " << back.error();
        EXPECT_TRUE(sameFiles(tree, back)) << "level " << level;

        // the same files give the same bytes
        EXPECT_TRUE(tree.toString(level) == bytes);

        if (level == 0) {
            stored = bytes.size();
        } else {
            EXPECT_TRUE(bytes.size() < stored / 2) << "level " << level << ": " << bytes.size() << " of " << stored;
        }
        previous = bytes.size();
    }
    EXPECT_TRUE(previous != 0);
}

TEST(ZTreeTests, the_xlsx_read_and_written_again_holds_the_same_files)
{
    const ZTree tree = ZipParser::loadFromFile("test.xlsx");
    ASSERT_TRUE(tree.isValid());
    const std::string bytes = tree.toString(6);
    const ZTree back = ZipParser::loadFromString(bytes);
    ASSERT_TRUE(back.isValid()) << back.error();
    EXPECT_TRUE(sameFiles(tree, back));
    // not much larger than what Excel made of it (76643 bytes)
    EXPECT_TRUE(bytes.size() < 85000u) << bytes.size();
}

TEST(ZTreeTests, an_archive_is_saved_to_a_file_and_loaded_from_it)
{
    ZTree tree = sample();
    ASSERT_TRUE(tree.saveToFile(std::string("saved_narrow.zip"))) << tree.error();
    ASSERT_TRUE(tree.saveToFile(std::wstring(L"saved_wide.zip"), 1)) << tree.error();

    const ZTree narrow = ZipParser::loadFromFile(std::string("saved_narrow.zip"));
    const ZTree wide = ZipParser::loadFromFile(std::wstring(L"saved_wide.zip"));
    ASSERT_TRUE(narrow.isValid()) << narrow.error();
    ASSERT_TRUE(wide.isValid()) << wide.error();
    EXPECT_TRUE(sameFiles(tree, narrow));
    EXPECT_TRUE(sameFiles(tree, wide));
    EXPECT_TRUE(readFile("saved_narrow.zip") == tree.toString());

    EXPECT_FALSE(tree.saveToFile(std::string("no_such_directory/saved.zip")));
    EXPECT_EQ(tree.error(), "cannot open the file for writing");

    std::remove("saved_narrow.zip");
    std::remove("saved_wide.zip");
}

TEST(ZipParserTests, a_damaged_file_is_found_by_its_checksum)
{
    ZTree tree;
    tree.add("a.txt", "the content of the first file");
    tree.add("b.txt", words(5000, 4));

    // stored: the content starts after the 30 bytes of the header and the name
    std::string stored = tree.toString(0);
    stored[30 + 5 + 3] ^= 0x01;
    const ZTree first = ZipParser::loadFromString(stored);
    EXPECT_FALSE(first.isValid());
    EXPECT_EQ(first.error(), "corrupt archive: wrong checksum of the file a.txt");
    EXPECT_EQ(first.files().size(), 0u);

    // compressed: a changed byte gives another content or no content at all
    const std::string packed = tree.toString(6);
    const size_t start = 30 + 5 + 29 + 30 + 5; // second file's data ("a.txt" is too short to compress)
    for (size_t at = start; at < start + 200; ++at) {
        std::string damaged = packed;
        damaged[at] ^= 0x10;
        const ZTree second = ZipParser::loadFromString(damaged);
        EXPECT_FALSE(second.isValid()) << "byte " << at;
        EXPECT_TRUE(second.error().find("b.txt") != std::string::npos) << second.error();
    }
}

TEST(ZipParserTests, what_is_not_supported_is_refused_with_a_reason)
{
    ZTree tree;
    tree.add("a.txt", words(1000, 5));
    const std::string archive = tree.toString(6);
    const size_t directory = directoryOf(archive);
    const size_t end = archive.size() - 22;
    ASSERT_TRUE(ZipParser::loadFromString(archive).isValid());

    std::string encrypted = archive;
    encrypted[directory + 8] |= 0x01;
    EXPECT_EQ(ZipParser::loadFromString(encrypted).error(), "encrypted archives are not supported: a.txt");

    std::string method = archive;
    method[directory + 10] = 14; // LZMA
    EXPECT_EQ(ZipParser::loadFromString(method).error(), "compression method 14 is not supported: a.txt");

    std::string big = archive;
    big[directory + 24] = big[directory + 25] = big[directory + 26] = big[directory + 27] = '\xFF';
    EXPECT_EQ(ZipParser::loadFromString(big).error(), "ZIP64 archives are not supported");

    std::string many = archive;
    many[end + 8] = many[end + 9] = many[end + 10] = many[end + 11] = '\xFF';
    EXPECT_EQ(ZipParser::loadFromString(many).error(), "ZIP64 archives are not supported");

    std::string parts = archive;
    parts[end + 4] = 1;
    EXPECT_EQ(ZipParser::loadFromString(parts).error(), "archives in several parts are not supported");

    // a wrong size of the content: more or fewer bytes than the file gives
    for (const int change : {1, -1}) {
        std::string size = archive;
        size[directory + 24] = static_cast<char>(size[directory + 24] + change);
        EXPECT_EQ(ZipParser::loadFromString(size).error(), "corrupt archive: cannot decompress the file a.txt");
    }

    // places that point outside the data
    std::string local = archive;
    local[directory + 42] = '\x7F';
    local[directory + 44] = '\x7F';
    EXPECT_EQ(ZipParser::loadFromString(local).error(), "corrupt archive: no header of the file a.txt");

    std::string table = archive;
    table[end + 18] = '\x7F';
    EXPECT_EQ(ZipParser::loadFromString(table).error(), "corrupt archive: the table of contents is outside the data");
}

TEST(ZipParserTests, an_archive_with_a_comment_is_read)
{
    const ZTree tree = sample();
    std::string archive = tree.toString(6);

    // a comment after the end record, which holds its length
    const std::string comment = "made by a test; PK\x05\x06 inside the comment is not the end record";
    std::string commented = archive;
    commented[commented.size() - 2] = static_cast<char>(comment.size());
    commented += comment;
    const ZTree back = ZipParser::loadFromString(commented);
    ASSERT_TRUE(back.isValid()) << back.error();
    EXPECT_TRUE(sameFiles(tree, back));

    // the longest comment there can be
    std::string longest = archive;
    longest[longest.size() - 2] = '\xFF';
    longest[longest.size() - 1] = '\xFF';
    longest += std::string(65535, 'c');
    EXPECT_TRUE(ZipParser::loadFromString(longest).isValid());

    // bytes after the comment: the end record no longer tells the truth about its length
    EXPECT_FALSE(ZipParser::loadFromString(commented + "x").isValid());
}

TEST(ZipParserTests, an_archive_cut_anywhere_is_refused)
{
    ZTree tree;
    tree.add("a.txt", words(3000, 6));
    tree.add("b.bin", noise(500, 7));
    tree.add("c/", "");
    const std::string archive = tree.toString(6);

    size_t refused = 0;
    for (size_t size = 0; size < archive.size(); ++size) {
        if (!ZipParser::loadFromString(archive.substr(0, size)).isValid()) {
            ++refused;
        }
    }
    EXPECT_EQ(refused, archive.size());
}

TEST(ZipParserTests, damaged_archives_never_read_or_write_outside)
{
    // Whether a damaged archive is still accepted is not the point (a changed date is harmless):
    // the address sanitizer must stay silent, and an accepted archive must hold checked files.
    ZTree tree;
    tree.add("a.txt", words(2000, 8));
    tree.add("dir/b.bin", noise(300, 9));
    tree.add("dir/c.bin", mixture(5000, 10));
    const std::string archive = tree.toString(6);
    const size_t directory = directoryOf(archive);

    Random random(12);
    size_t accepted = 0;
    for (int i = 0; i < 30000; ++i) {
        std::string damaged = archive;
        const size_t changes = 1 + random.below(3);
        for (size_t c = 0; c < changes; ++c) {
            // half of the damage in the table of contents and the end record
            const size_t at = random.below(2) == 0 ? directory + random.below(archive.size() - directory)
                                                   : random.below(archive.size());
            damaged[at] = static_cast<char>(random.next());
        }
        const ZTree back = ZipParser::loadFromString(damaged);
        if (back.isValid()) {
            ++accepted;
            EXPECT_TRUE(back.files().size() <= 3u);
        } else {
            EXPECT_TRUE(!back.error().empty());
            EXPECT_EQ(back.files().size(), 0u);
        }
    }
    EXPECT_TRUE(accepted < 30000u);

    const std::string xlsx = readFile("test.xlsx");
    for (int i = 0; i < 300; ++i) {
        std::string damaged = xlsx;
        damaged[random.below(damaged.size())] = static_cast<char>(random.next());
        ZipParser::loadFromString(damaged);
    }
}
