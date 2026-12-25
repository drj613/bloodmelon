# SPDX-License-Identifier: GPL-3.0-or-later
# wifivec: vectors for the Wi-Fi unit from the reference core. Test tooling only.
cmake_minimum_required(VERSION 3.18)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/Wifi.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(wifivec C CXX)

# The console and the platform layer are refcore's, with its hooks build of the
# core. The transport is this tool's, so refcore's is renamed out of the way.
set(REFCORE "${CMAKE_CURRENT_SOURCE_DIR}/../refcore")
set(REFCORE_HOOKS ON CACHE BOOL "")
add_subdirectory("${REFCORE}" refcore EXCLUDE_FROM_ALL)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(wifivec
    src/main.cpp
    src/rig.cpp
    src/script.cpp
    src/cases.cpp
    src/bench.cpp
    src/pair.cpp
    src/replay.cpp
    ${REFCORE}/src/heap.cpp
    ${REFCORE}/src/machine.cpp
    ${REFCORE}/src/platform.cpp
    ${REFCORE}/src/stream.cpp)
set_target_properties(wifivec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

set(renamed)
foreach (name Begin End SendPacket RecvPacket SendCmd SendReply SendAck RecvHostPacket RecvReplies)
    list(APPEND renamed "MP_${name}=Unused_MP_${name}")
endforeach()
list(APPEND renamed "Net_SendPacket=Unused_Net_SendPacket" "Net_RecvPacket=Unused_Net_RecvPacket")
set_source_files_properties(${REFCORE}/src/platform.cpp PROPERTIES COMPILE_DEFINITIONS "${renamed}")

# The two files of the unit can count their lines, for cover.py. Speed is counted
# on a build without it.
option(WIFIVEC_COVERAGE "count the lines of Wifi.cpp and WifiAP.cpp" ON)
set(patched "${CMAKE_BINARY_DIR}/melonds-patched/src")
if (WIFIVEC_COVERAGE)
    set_source_files_properties(${patched}/Wifi.cpp ${patched}/WifiAP.cpp
        TARGET_DIRECTORY core PROPERTIES COMPILE_OPTIONS "--coverage")
endif()

# NDS.h layout depends on these; they must match how core was compiled.
target_compile_definitions(wifivec PRIVATE GDBSTUB_ENABLED REFCORE_HOOKS)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(wifivec PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(wifivec PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_include_directories(wifivec PRIVATE ${REFCORE}/src ${REFCORE}/hooks)
target_link_options(wifivec PRIVATE --coverage)
target_link_libraries(wifivec PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
