# SPDX-License-Identifier: GPL-3.0-or-later
# r3dvec: vectors for core/render3d from the reference core. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/GPU3D_Soft.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(r3dvec C CXX)

set(ENABLE_JIT OFF CACHE BOOL "")
set(ENABLE_GDBSTUB OFF CACHE BOOL "")
set(ENABLE_OGLRENDERER OFF CACHE BOOL "")
set(BUILD_QT_SDL OFF CACHE BOOL "")
add_subdirectory("${MELONDS_SRC}" melonds EXCLUDE_FROM_ALL)

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# The console setup and platform layer are refcore's.
set(REFCORE "${CMAKE_CURRENT_SOURCE_DIR}/../refcore/src")
add_executable(r3dvec
    src/main.cpp
    src/scene.cpp
    src/reference.cpp
    src/constructed.cpp
    src/dump.cpp
    ${REFCORE}/heap.cpp
    ${REFCORE}/machine.cpp
    ${REFCORE}/platform.cpp)
set_target_properties(r3dvec PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
target_include_directories(r3dvec PRIVATE ${REFCORE})
# NDS.h layout depends on this; it must match how core was compiled.
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(r3dvec PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(r3dvec PRIVATE ARCHITECTURE_ARM64=1)
endif()
target_compile_options(r3dvec PRIVATE -Wall -Wextra -Wno-unused-parameter)
target_link_libraries(r3dvec PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
