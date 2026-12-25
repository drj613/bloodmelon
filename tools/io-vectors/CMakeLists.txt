# SPDX-License-Identifier: GPL-3.0-or-later
# iovec: vectors for the I/O units from the reference core. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/NDS.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(iovec C CXX)

# The core with refcore's hooks, patched in a private copy inside the build directory.
set(REFCORE "${CMAKE_CURRENT_SOURCE_DIR}/../refcore")
set(CORE_SRC "${CMAKE_BINARY_DIR}/melonds-patched")
file(REMOVE_RECURSE "${CORE_SRC}")
file(COPY "${MELONDS_SRC}/CMakeLists.txt" "${MELONDS_SRC}/cmake" "${MELONDS_SRC}/src" DESTINATION "${CORE_SRC}")
file(GLOB patches "${REFCORE}/patches/*.patch")
list(SORT patches)
foreach (p IN LISTS patches)
    execute_process(COMMAND ${CMAKE_COMMAND} -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}"
                            git apply --whitespace=nowarn "${p}"
                    WORKING_DIRECTORY "${CORE_SRC}" RESULT_VARIABLE rc)
    if (NOT rc EQUAL 0)
        message(FATAL_ERROR "Patch does not apply to this melonDS tree: ${p}")
    endif()
endforeach()

set(ENABLE_JIT OFF CACHE BOOL "")
set(ENABLE_GDBSTUB OFF CACHE BOOL "")
set(ENABLE_OGLRENDERER OFF CACHE BOOL "")
set(BUILD_QT_SDL OFF CACHE BOOL "")
add_subdirectory("${CORE_SRC}" melonds EXCLUDE_FROM_ALL)
target_include_directories(core PRIVATE "${REFCORE}/hooks")
target_compile_definitions(core PRIVATE REFCORE_HOOKS)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(iovec
    src/main.cpp
    ${REFCORE}/src/heap.cpp
    ${REFCORE}/src/machine.cpp
    ${REFCORE}/src/platform.cpp
    ${REFCORE}/src/stream.cpp)
set_target_properties(iovec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# NDS.h layout depends on this; it must match how core was compiled.
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(iovec PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(iovec PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_compile_definitions(iovec PRIVATE REFCORE_HOOKS)
target_include_directories(iovec PRIVATE "${REFCORE}/src" "${REFCORE}/hooks")
# The core's log lines say which register accesses it does not handle, and a
# write to HALTCNT for GBA mode ends in Platform::SignalStop.
target_link_options(iovec PRIVATE
    "-Wl,--wrap=_ZN7melonDS8Platform3LogENS0_8LogLevelEPKcz"
    "-Wl,--wrap=_ZN7melonDS8Platform10SignalStopENS0_10StopReasonEPv")
target_link_libraries(iovec PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
