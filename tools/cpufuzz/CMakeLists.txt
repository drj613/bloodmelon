# SPDX-License-Identifier: GPL-3.0-or-later
# cpufuzz: single-instruction test vectors from the melonDS interpreter. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/ARM_InstrTable.h")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(cpufuzz C CXX)

set(ENABLE_JIT ON CACHE BOOL "")          # compiled in, never enabled
set(ENABLE_GDBSTUB ON CACHE BOOL "")
set(ENABLE_OGLRENDERER OFF CACHE BOOL "")
set(BUILD_QT_SDL OFF CACHE BOOL "")
add_subdirectory("${MELONDS_SRC}" melonds EXCLUDE_FROM_ALL)

# Handler names, one per table entry, in the order of the core's two dispatch tables.
set(NAMES_INC "${CMAKE_BINARY_DIR}/handler_names.inc")
add_custom_command(OUTPUT "${NAMES_INC}"
    COMMAND ${CMAKE_COMMAND} "-DIN=${MELONDS_SRC}/src/ARM_InstrTable.h" "-DOUT=${NAMES_INC}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/handler_names.cmake"
    DEPENDS "${MELONDS_SRC}/src/ARM_InstrTable.h" "${CMAKE_CURRENT_SOURCE_DIR}/cmake/handler_names.cmake"
    VERBATIM)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(cpufuzz
    src/gen.cpp
    src/heap.cpp
    src/main.cpp
    src/platform.cpp
    src/ref.cpp
    "${NAMES_INC}")
set_target_properties(cpufuzz PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(cpufuzz PRIVATE "${CMAKE_BINARY_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/src")
# NDS.h layout depends on these; they must match how core was compiled.
target_compile_definitions(cpufuzz PRIVATE GDBSTUB_ENABLED)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(cpufuzz PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(cpufuzz PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_compile_options(cpufuzz PRIVATE -Wall -Wextra -Wno-unused-parameter)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)
# A_BLX_IMM is the one handler Execute() calls without going through a table.
target_link_options(cpufuzz PRIVATE "-Wl,--wrap=_ZN7melonDS14ARMInterpreter9A_BLX_IMMEPNS_3ARME")
target_link_libraries(cpufuzz PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
