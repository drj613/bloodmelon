# SPDX-License-Identifier: GPL-3.0-or-later
# linkrun: two consoles in one process, linked by local wireless. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
set(MELONDS_BUILD "" CACHE PATH "Optional: a build directory that already holds melonds/src/libcore.a made from MELONDS_SRC with the flags of tools/refcore. Without it the core is built here.")
option(LINKCORE_COUNT "Count executed ARM instructions: builds a patched private copy of the core" OFF)
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/NDS.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(linkcore C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

set(CORE_SRC "${MELONDS_SRC}")
if (LINKCORE_COUNT)
    if (MELONDS_BUILD)
        message(FATAL_ERROR "LINKCORE_COUNT builds its own core: leave MELONDS_BUILD empty")
    endif()
    set(CORE_SRC "${CMAKE_BINARY_DIR}/melonds-counting")
    file(REMOVE_RECURSE "${CORE_SRC}")
    file(COPY "${MELONDS_SRC}/CMakeLists.txt" "${MELONDS_SRC}/cmake" "${MELONDS_SRC}/src" DESTINATION "${CORE_SRC}")
    execute_process(COMMAND ${CMAKE_COMMAND} -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}"
                            git apply --whitespace=nowarn "${CMAKE_CURRENT_SOURCE_DIR}/patches/count.patch"
                    WORKING_DIRECTORY "${CORE_SRC}" RESULT_VARIABLE rc)
    if (NOT rc EQUAL 0)
        message(FATAL_ERROR "patches/count.patch does not apply to this melonDS tree")
    endif()
endif()

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

# LocalMP.cpp is the stock transport, used by --transport stock.
add_executable(linkrun
    src/heap.cpp
    src/main.cpp
    src/link.cpp
    src/console.cpp
    src/platform.cpp
    "${CORE_SRC}/src/net/LocalMP.cpp")
set_target_properties(linkrun PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

if (MELONDS_BUILD)
    set(CORE_LIBS "${MELONDS_BUILD}/melonds/src/libcore.a" "${MELONDS_BUILD}/melonds/src/teakra/src/libteakra.a")
    target_include_directories(linkrun PRIVATE "${MELONDS_SRC}/src" "${MELONDS_BUILD}/melonds/src")
    # These must match how the core was compiled; they change structure layouts.
    target_compile_definitions(linkrun PRIVATE JIT_ENABLED)
    target_compile_options(linkrun PRIVATE -fwrapv -Wno-invalid-offsetof)
else()
    set(ENABLE_JIT ON CACHE BOOL "")          # compiled in; off at run time
    set(ENABLE_GDBSTUB ON CACHE BOOL "")
    set(ENABLE_OGLRENDERER OFF CACHE BOOL "")
    set(BUILD_QT_SDL OFF CACHE BOOL "")
    add_subdirectory("${CORE_SRC}" melonds EXCLUDE_FROM_ALL)
    set(CORE_LIBS core)
endif()
target_compile_definitions(linkrun PRIVATE GDBSTUB_ENABLED)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(linkrun PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(linkrun PRIVATE ARCHITECTURE_ARM64=1)
endif()
if (LINKCORE_COUNT)
    target_compile_definitions(linkrun PRIVATE LINKCORE_COUNT)
endif()
target_link_libraries(linkrun PRIVATE ${CORE_LIBS} ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
