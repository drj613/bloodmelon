# SPDX-License-Identifier: GPL-3.0-or-later
# g3dvec: vectors for core/geometry from the reference core. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/GPU3D.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(g3dvec C CXX)

# A private copy of the core gets the hooks; the given tree stays untouched. A file is
# rewritten only when it changes, so a second configure does not rebuild the core.
set(CORE_SRC "${CMAKE_BINARY_DIR}/melonds-patched")
set(CORE_NEW "${CMAKE_BINARY_DIR}/melonds-new")
file(REMOVE_RECURSE "${CORE_NEW}")
file(COPY "${MELONDS_SRC}/CMakeLists.txt" "${MELONDS_SRC}/cmake" "${MELONDS_SRC}/src"
     DESTINATION "${CORE_NEW}")
# GIT_CEILING_DIRECTORIES stops git from treating an enclosing repository as the target.
execute_process(COMMAND ${CMAKE_COMMAND} -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}"
                        git apply --whitespace=nowarn
                        "${CMAKE_CURRENT_SOURCE_DIR}/patches/0001-geometry-hooks.patch"
                WORKING_DIRECTORY "${CORE_NEW}" RESULT_VARIABLE rc)
if (NOT rc EQUAL 0)
    message(FATAL_ERROR "The hooks patch does not apply to this melonDS tree")
endif()
file(GLOB_RECURSE core_files RELATIVE "${CORE_NEW}" "${CORE_NEW}/*")
foreach (f IN LISTS core_files)
    configure_file("${CORE_NEW}/${f}" "${CORE_SRC}/${f}" COPYONLY)
endforeach()

set(ENABLE_JIT OFF CACHE BOOL "")
set(ENABLE_GDBSTUB OFF CACHE BOOL "")
set(ENABLE_OGLRENDERER OFF CACHE BOOL "")
set(BUILD_QT_SDL OFF CACHE BOOL "")
add_subdirectory("${CORE_SRC}" melonds EXCLUDE_FROM_ALL)
target_include_directories(core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The console setup and platform layer are refcore's.
set(REFCORE "${CMAKE_CURRENT_SOURCE_DIR}/../refcore/src")
add_executable(g3dvec
    src/main.cpp
    src/vectors.cpp
    src/record.cpp
    src/constructed.cpp
    src/bench.cpp
    ${REFCORE}/heap.cpp
    ${REFCORE}/machine.cpp
    ${REFCORE}/platform.cpp)
set_target_properties(g3dvec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(g3dvec PRIVATE ${REFCORE} src)
# NDS.h layout depends on this; it must match how core was compiled.
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(g3dvec PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(g3dvec PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_compile_options(g3dvec PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(g3dvec PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
