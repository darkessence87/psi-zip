cmake_minimum_required(VERSION 3.16)

if(NOT DEFINED PSI_CMAKE_DIR)
    # Resolution order for psi-cmake:
    #   1. sibling checkout (sub-modules/psi-cmake) - developer setup
    #   2. FetchContent from GitHub - standalone clone with internet
    get_filename_component(_psi_sibling_cmake "${CMAKE_CURRENT_LIST_DIR}/../psi-cmake" ABSOLUTE)
    if(EXISTS "${_psi_sibling_cmake}/init.cmake")
        include(${_psi_sibling_cmake}/init.cmake)
    else()
        message(STATUS "psi-cmake not found locally - fetching from GitHub")
        include(FetchContent)
        FetchContent_Declare(psi-cmake
            GIT_REPOSITORY https://github.com/darkessence87/psi-cmake.git
            GIT_TAG        master
            GIT_SHALLOW    TRUE
        )
        FetchContent_MakeAvailable(psi-cmake)
        include(${psi-cmake_SOURCE_DIR}/init.cmake)
    endif()
endif()

include(${PSI_CMAKE_DIR}/project.cmake)
project(${projectName} LANGUAGES C CXX)
include(${PSI_CMAKE_DIR}/main.cmake)