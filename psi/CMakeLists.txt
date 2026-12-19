set(SOURCES
    src/psi/zip/Crc32.cpp
    src/psi/zip/Deflate.cpp
    src/psi/zip/Inflate.cpp
    src/psi/zip/ZipParser.cpp
    src/psi/zip/ZTree.cpp
)

set(target_lib "psi-zip")

add_library(${target_lib} STATIC ${SOURCES})
add_library(psi::zip ALIAS ${target_lib})

target_include_directories(${target_lib}
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src
        ${CMAKE_CURRENT_SOURCE_DIR}/src/psi/zip
)

psi_config_target(${target_lib})

set(TEST_SRC
    tests/DeflateTests.cpp
    tests/ZipParserTests.cpp
)
psi_make_tests("Zip" "${TEST_SRC}" "${target_lib}")

if(${PSI_BUILD_TESTS})
    # the tests of Deflate and CRC-32 use the headers that are not part of the interface
    target_include_directories(PSI_TEST_Zip PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/psi/zip)
    add_custom_command(TARGET PSI_TEST_Zip POST_BUILD COMMAND ${CMAKE_COMMAND} -E copy_directory ${CMAKE_CURRENT_LIST_DIR}/tests/test_data ${BUILD_OUT})
endif()

psi_make_examples("1_ZipExamples" "examples/1_ZipExamples.cpp" "${target_lib}")
