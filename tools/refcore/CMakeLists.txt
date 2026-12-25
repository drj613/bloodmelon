# SPDX-License-Identifier: GPL-3.0-or-later
# refcore: headless melonDS core harness. Test tooling only.
cmake_minimum_required(VERSION 3.16)

set(MELONDS_SRC "" CACHE PATH "melonDS source tree (the directory with the top-level CMakeLists.txt). It is only read.")
if (NOT MELONDS_SRC OR NOT EXISTS "${MELONDS_SRC}/src/NDS.cpp")
    message(FATAL_ERROR "Pass -DMELONDS_SRC=<melonDS source tree>")
endif()
option(REFCORE_HOOKS "Build against a patched copy of the core with trace, event, raw-audio and boundary hooks" OFF)

# Same release flags as a stock melonDS build. Must be set before project().
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${MELONDS_SRC}/cmake/DefaultBuildFlags.cmake")
if (NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release CACHE STRING "Build type" FORCE)
endif()
project(refcore C CXX)

set(CORE_SRC "${MELONDS_SRC}")
if (REFCORE_HOOKS)
    # Patch a private copy inside the build directory; the given tree stays untouched.
    set(CORE_SRC "${CMAKE_BINARY_DIR}/melonds-patched")
    file(REMOVE_RECURSE "${CORE_SRC}")
    file(COPY "${MELONDS_SRC}/CMakeLists.txt" "${MELONDS_SRC}/cmake" "${MELONDS_SRC}/src"
         DESTINATION "${CORE_SRC}")
    file(GLOB patches "${CMAKE_CURRENT_SOURCE_DIR}/patches/*.patch")
    list(SORT patches)
    foreach (p IN LISTS patches)
        # GIT_CEILING_DIRECTORIES stops git from treating an enclosing repository as the target.
        execute_process(COMMAND ${CMAKE_COMMAND} -E env "GIT_CEILING_DIRECTORIES=${CMAKE_BINARY_DIR}"
                                git apply --whitespace=nowarn "${p}"
                        WORKING_DIRECTORY "${CORE_SRC}" RESULT_VARIABLE rc)
        if (NOT rc EQUAL 0)
            message(FATAL_ERROR "Patch does not apply to this melonDS tree: ${p}")
        endif()
    endforeach()
endif()

set(ENABLE_JIT ON CACHE BOOL "")          # compiled in; the harness leaves it off at run time
set(ENABLE_GDBSTUB ON CACHE BOOL "")
set(ENABLE_OGLRENDERER OFF CACHE BOOL "") # no frontend, software renderer only
set(BUILD_QT_SDL OFF CACHE BOOL "")
add_subdirectory("${CORE_SRC}" melonds EXCLUDE_FROM_ALL)
if (REFCORE_HOOKS)
    target_include_directories(core PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/hooks")
    target_compile_definitions(core PRIVATE REFCORE_HOOKS)
endif()

find_package(ZLIB REQUIRED)
find_package(Threads REQUIRED)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

add_executable(refcore
    src/heap.cpp
    src/main.cpp
    src/machine.cpp
    src/platform.cpp
    src/record.cpp
    src/measure.cpp
    src/memory.cpp
    src/trace.cpp
    src/oracle.cpp
    src/stream.cpp
    src/join.cpp
    src/quirks.cpp
    src/cases.cpp
    src/pictures.cpp)
set_target_properties(refcore PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")
# NDS.h layout depends on these; they must match how core was compiled.
target_compile_definitions(refcore PRIVATE GDBSTUB_ENABLED)
if (CMAKE_SYSTEM_PROCESSOR MATCHES "x86_64|AMD64")
    target_compile_definitions(refcore PRIVATE ARCHITECTURE_x86_64=1)
elseif (CMAKE_SYSTEM_PROCESSOR MATCHES "aarch64|arm64")
    target_compile_definitions(refcore PRIVATE ARCHITECTURE_ARM64=1)
endif()
if (REFCORE_HOOKS)
    target_compile_definitions(refcore PRIVATE REFCORE_HOOKS)
endif()
target_include_directories(refcore PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/hooks")
target_link_libraries(refcore PRIVATE core ZLIB::ZLIB Threads::Threads ${CMAKE_DL_LIBS} rt)
