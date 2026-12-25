# SPDX-License-Identifier: GPL-3.0-or-later
# cartvec: register sequences for the cartridge slot from the reference core. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/NDSCart.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(cartvec C CXX)

# The console, the platform layer and the stream recorder are refcore's, with its
# hooks build of the core.
set(REFCORE "${CMAKE_CURRENT_SOURCE_DIR}/../refcore")
set(REFCORE_HOOKS ON CACHE BOOL "")
add_subdirectory("${REFCORE}" refcore EXCLUDE_FROM_ALL)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cartvec
    src/main.cpp
    ${REFCORE}/src/heap.cpp
    ${REFCORE}/src/machine.cpp
    ${REFCORE}/src/platform.cpp
    ${REFCORE}/src/stream.cpp)
set_target_properties(cartvec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# The stream also records what the reference hands to the frontend's save file.
set_source_files_properties(${REFCORE}/src/platform.cpp
    PROPERTIES COMPILE_DEFINITIONS "WriteNDSSave=WriteNDSSaveRefcore")
# NDS.h layout depends on these; they must match how core was compiled.
target_compile_definitions(cartvec PRIVATE GDBSTUB_ENABLED REFCORE_HOOKS)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(cartvec PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(cartvec PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_include_directories(cartvec PRIVATE ${REFCORE}/src ${REFCORE}/hooks)
target_link_libraries(cartvec PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
