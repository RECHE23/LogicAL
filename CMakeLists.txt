# Build system for LogicAL. Single source of truth for compilation: the warning policy, the sanitizer and coverage
# variants, and the test, fuzz-driver and benchmark executables. The root Makefile is a thin orchestrator over it.
#
# LogicAL is a header-only leaf library: it depends on nothing but the C++ standard library.
cmake_minimum_required(VERSION 3.16)

# The version has one source, pyproject.toml (which `make release` bumps and setup.py reads): a literal here would
# drift from the Python package, since the release bumps pyproject.toml and __init__.py alone.
file(READ "${CMAKE_CURRENT_LIST_DIR}/pyproject.toml" _logical_pyproject)
if(NOT _logical_pyproject MATCHES "[\r\n]version = \"([0-9]+\\.[0-9]+\\.[0-9]+)\"")
  message(FATAL_ERROR "LogicAL: could not parse the project version from pyproject.toml")
endif()
project(logical VERSION "${CMAKE_MATCH_1}" LANGUAGES CXX)

# Fetches a header-only dependency's SOURCE, running none of its CMake. FetchContent_Populate(<name>), the source-only
# spelling, is deprecated from CMake 3.30 (CMP0169); MakeAvailable with a SOURCE_SUBDIR that holds no CMakeLists.txt
# fetches the same tree and adds nothing. The old spelling stays only for the 3.16/3.17 floor, which has no
# SOURCE_SUBDIR. A macro, so <name>_SOURCE_DIR lands in the caller.
include(FetchContent)
macro(logical_fetch_source name repo tag)
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.18)
        FetchContent_Declare(${name} GIT_REPOSITORY "${repo}" GIT_TAG "${tag}" SOURCE_SUBDIR no-cmake-here)
        FetchContent_MakeAvailable(${name})
    else()
        FetchContent_Declare(${name} GIT_REPOSITORY "${repo}" GIT_TAG "${tag}")
        FetchContent_GetProperties(${name})
        if(NOT ${name}_POPULATED)
            FetchContent_Populate(${name})
        endif()
    endif()
endmacro()

# ccache as the compiler launcher when found (a no-op otherwise): the coverage, sanitizer and two-compiler gates
# rebuild from scratch, and the compile-time solves in the tests make each object costly.
option(USE_CCACHE "Use ccache as the compiler launcher when found" ON)
if(USE_CCACHE)
    find_program(CCACHE_PROGRAM ccache)
    if(CCACHE_PROGRAM)
        set(CMAKE_CXX_COMPILER_LAUNCHER "${CCACHE_PROGRAM}")
    endif()
endif()

# compile_commands.json in the build tree, for clangd (.clangd) and clang-tidy.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LOGICAL_BUILD_TESTS "Build the C++ test suite (needs SciForge's test harness)" ON)
option(LOGICAL_BUILD_FUZZ "Build the fuzz drivers (fuzz/*_driver.cpp)" OFF)
option(LOGICAL_BUILD_BENCHMARKS "Build the benchmarks (benchmarks/bench_*.cpp; needs SciForge's bench collector)" OFF)
option(LOGICAL_BUILD_COMPETE "Build the head-to-head benchmark runners (benchmarks/compete/*_runner.cpp)" OFF)
option(LOGICAL_SANITIZE "Build the tests with AddressSanitizer + UndefinedBehaviorSanitizer" OFF)
option(LOGICAL_COVERAGE "Build the tests with LLVM source-based coverage instrumentation" OFF)
# The test sources, as a glob under tests/: every test_*.cpp by default; a narrower one (test_core_*.cpp) builds one
# layer's tests alone, for its coverage.
set(LOGICAL_TEST_PATTERN "test_*.cpp" CACHE STRING "Glob, under tests/, of the test sources to build")

# Header-only library: consumers link logical::logical to get the include path and C++20.
add_library(logical INTERFACE)
add_library(logical::logical ALIAS logical)
target_include_directories(logical INTERFACE
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<INSTALL_INTERFACE:include>)
target_compile_features(logical INTERFACE cxx_std_20)
# The parallel parts (logical/core/race.hpp and the SAT, ASP and CSP portfolios on it) run threads; everything else
# needs only the standard library.
find_package(Threads REQUIRED)
target_link_libraries(logical INTERFACE Threads::Threads)

include(GNUInstallDirs)
install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})

# find_package(logical CONFIG) support: the interface target exported with a config package, so a downstream CMake
# project consumes the installed library as
#   find_package(logical CONFIG REQUIRED)
#   target_link_libraries(app PRIVATE logical::logical)
install(TARGETS logical EXPORT logicalTargets)
install(EXPORT logicalTargets
    NAMESPACE logical::
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/logical)
include(CMakePackageConfigHelpers)
configure_package_config_file(
    ${CMAKE_CURRENT_SOURCE_DIR}/cmake/logicalConfig.cmake.in
    ${CMAKE_CURRENT_BINARY_DIR}/logicalConfig.cmake
    INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/logical)
# Calendar versions: a breaking change waits for a month's first release (YYYY.M.0), so any version of the same
# year and month is compatible with an earlier one; SameMinorVersion says exactly that.
write_basic_package_version_file(
    ${CMAKE_CURRENT_BINARY_DIR}/logicalConfigVersion.cmake
    VERSION ${PROJECT_VERSION}
    COMPATIBILITY SameMinorVersion
    ARCH_INDEPENDENT)
install(FILES
    ${CMAKE_CURRENT_BINARY_DIR}/logicalConfig.cmake
    ${CMAKE_CURRENT_BINARY_DIR}/logicalConfigVersion.cmake
    DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/logical)

if(NOT CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    return()
endif()

# The warnings every executable of this tree is built with, as errors. -Wshadow, -Wconversion and -Wsign-conversion
# are MSVC /W4's C4456-C4459, C4244 and C4245/C4389, which a POSIX-only gate would otherwise first see in CI.
# MSVC's constant evaluator stops after 100 000 steps by default where GCC allows 2^25 operations: the compile-time
# solves in the tests are sized for GCC's and Clang's defaults, so MSVC is given GCC's.
function(logical_strict_warnings target)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /Zc:__cplusplus /EHsc /utf-8 /permissive- /bigobj
                                                 /constexpr:steps33554432)
    else()
        target_compile_options(${target} PRIVATE
            -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror)
    endif()
    set_target_properties(${target} PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS OFF)
endfunction()

# SciForge's headers: the test harness (<sciforge/test/framework.hpp>) and the bench collector
# (<sciforge/bench.hpp>), never carried as a local copy and never shipped. Two modes:
#  * local development: a sibling checkout, used live (../sciforge; -DSCIFORGE_INCLUDE_DIR=/path overrides it);
#  * CI and reproducible builds: -DLOGICAL_FETCH_SCIFORGE=ON fetches SciForge at the pinned tag.
if(LOGICAL_BUILD_TESTS OR LOGICAL_BUILD_BENCHMARKS)
    option(LOGICAL_FETCH_SCIFORGE "Fetch SciForge (test harness, bench collector) with FetchContent" OFF)
    set(SCIFORGE_INCLUDE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../sciforge/include"
        CACHE PATH "Path to SciForge's include directory (the sibling checkout by default)")
    set(SCIFORGE_REPO "https://github.com/RECHE23/sciforge"
        CACHE STRING "SciForge git repository (path or URL) when fetching")
    set(SCIFORGE_TAG "v2026.12.0" CACHE STRING "SciForge git tag when fetching")
    if(LOGICAL_FETCH_SCIFORGE)
        logical_fetch_source(sciforge "${SCIFORGE_REPO}" "${SCIFORGE_TAG}")
        set(SCIFORGE_INCLUDE_DIR "${sciforge_SOURCE_DIR}/include")
    endif()
    if(NOT EXISTS "${SCIFORGE_INCLUDE_DIR}/sciforge/test/framework.hpp")
        message(FATAL_ERROR
            "SciForge not found at SCIFORGE_INCLUDE_DIR='${SCIFORGE_INCLUDE_DIR}'. "
            "Use -DLOGICAL_FETCH_SCIFORGE=ON, set -DSCIFORGE_INCLUDE_DIR=/path/to/sciforge/include, "
            "or configure with -DLOGICAL_BUILD_TESTS=OFF.")
    endif()
endif()

if(LOGICAL_SANITIZE AND MSVC)
    message(FATAL_ERROR "LOGICAL_SANITIZE requires a GCC/Clang-family compiler")
endif()
if(LOGICAL_COVERAGE AND NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "LOGICAL_COVERAGE requires a Clang-family compiler")
endif()

# The instrumentation the sanitizer variant adds to an executable. -fno-sanitize-recover: undefined behaviour stops
# the run, where recovering prints a line and the test passes.
function(logical_instrument target)
    if(LOGICAL_SANITIZE)
        target_compile_options(${target} PRIVATE
            -fsanitize=address,undefined -fno-sanitize-recover=undefined -fno-omit-frame-pointer -g -O1)
        target_link_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=undefined)
    endif()
endfunction()

if(LOGICAL_BUILD_TESTS)
    enable_testing()
    # tests/main.cpp and the test_*.cpp files: other .cpp files under tests/ (a layer's scratch main) are not the
    # suite's.
    file(GLOB LOGICAL_TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/tests/${LOGICAL_TEST_PATTERN}")
    add_executable(logical_tests_bin tests/main.cpp ${LOGICAL_TEST_SOURCES})
    target_link_libraries(logical_tests_bin PRIVATE logical::logical)
    target_include_directories(logical_tests_bin PRIVATE "${SCIFORGE_INCLUDE_DIR}")
    logical_strict_warnings(logical_tests_bin)
    logical_instrument(logical_tests_bin)
    if(LOGICAL_COVERAGE)
        # Atomic counters: the portfolio tests run the solver on several threads, and plain increments lose updates,
        # so a branch count derived from two others can come out 0 (or wrap below it) and fail the gate at random.
        target_compile_options(logical_tests_bin PRIVATE -fprofile-instr-generate -fcoverage-mapping -fprofile-update=atomic -O0 -g)
        target_link_options(logical_tests_bin PRIVATE -fprofile-instr-generate)
    endif()
    add_test(NAME run_tests COMMAND $<TARGET_FILE:logical_tests_bin>)
endif()

# One executable per fuzz/<layer>_driver.cpp, named <layer>_driver, under fuzz/ in the build tree: the campaigns
# (fuzz/<layer>.py --driver PATH) run them.
if(LOGICAL_BUILD_FUZZ)
    file(GLOB LOGICAL_FUZZ_DRIVERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/fuzz/*_driver.cpp")
    foreach(source IN LISTS LOGICAL_FUZZ_DRIVERS)
        get_filename_component(name "${source}" NAME_WE)
        add_executable(${name} "${source}")
        target_link_libraries(${name} PRIVATE logical::logical)
        logical_strict_warnings(${name})
        logical_instrument(${name})
        set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/fuzz")
    endforeach()
endif()

# One executable per benchmarks/bench_<layer>.cpp, under benchmarks/ in the build tree, writing its run as
# sciforge.bench's JSON. Benchmarks inform; they never gate, and are never built instrumented.
if(LOGICAL_BUILD_BENCHMARKS)
    file(GLOB LOGICAL_BENCHMARKS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/bench_*.cpp")
    foreach(source IN LISTS LOGICAL_BENCHMARKS)
        get_filename_component(name "${source}" NAME_WE)
        add_executable(${name} "${source}")
        target_link_libraries(${name} PRIVATE logical::logical)
        target_include_directories(${name} PRIVATE "${SCIFORGE_INCLUDE_DIR}")
        logical_strict_warnings(${name})
        set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/benchmarks")
    endforeach()
endif()

# Native head-to-head benchmark runners (benchmarks/compete/*_runner.cpp), built optimised and dependency-free.
# graph_boost_runner and graph_lemon_runner are not in the glob loop: each is built only when its headers are
# present, and the LEMON runner is C++17 because LEMON 1.3.1 calls std::allocator::construct (removed in C++20).
if(LOGICAL_BUILD_COMPETE)
    file(GLOB LOGICAL_COMPETE_RUNNERS CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/compete/*_runner.cpp")
    foreach(source IN LISTS LOGICAL_COMPETE_RUNNERS)
        get_filename_component(name "${source}" NAME_WE)
        if(name STREQUAL "graph_boost_runner" OR name STREQUAL "graph_lemon_runner")
            continue()
        endif()
        add_executable(${name} "${source}")
        target_link_libraries(${name} PRIVATE logical::logical)
        logical_strict_warnings(${name})
        set_target_properties(${name} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/compete")
    endforeach()

    include(CheckIncludeFileCXX)
    set(CMAKE_REQUIRED_QUIET ON)
    set(CMAKE_REQUIRED_FLAGS "-std=c++20")
    check_include_file_cxx("boost/graph/adjacency_list.hpp" LOGICAL_HAVE_BOOST_GRAPH)
    set(CMAKE_REQUIRED_FLAGS "-std=c++17")
    check_include_file_cxx("lemon/list_graph.h" LOGICAL_HAVE_LEMON)
    unset(CMAKE_REQUIRED_FLAGS)
    unset(CMAKE_REQUIRED_QUIET)

    # Same warning flags as logical_strict_warnings, without forcing C++20 on the LEMON runner.
    function(logical_compete_optional name definition standard)
        add_executable(${name} "${CMAKE_CURRENT_SOURCE_DIR}/benchmarks/compete/${name}.cpp")
        target_compile_definitions(${name} PRIVATE ${definition})
        if(MSVC)
            target_compile_options(${name} PRIVATE /W4 /WX /Zc:__cplusplus /EHsc /utf-8 /permissive- /bigobj)
        else()
            target_compile_options(${name} PRIVATE
                -Wall -Wextra -Wpedantic -Wshadow -Wconversion -Wsign-conversion -Werror)
        endif()
        set_target_properties(${name} PROPERTIES
            CXX_STANDARD ${standard}
            CXX_STANDARD_REQUIRED ON
            CXX_EXTENSIONS OFF
            RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/compete")
    endfunction()

    if(LOGICAL_HAVE_BOOST_GRAPH)
        logical_compete_optional(graph_boost_runner LOGICAL_COMPETE_BOOST 20)
        message(STATUS "compete: building graph_boost_runner (Boost.Graph)")
    else()
        message(STATUS "compete: skipping graph_boost_runner (boost/graph/adjacency_list.hpp not found; install libboost-graph-dev)")
    endif()
    if(LOGICAL_HAVE_LEMON)
        logical_compete_optional(graph_lemon_runner LOGICAL_COMPETE_LEMON 17)
        message(STATUS "compete: building graph_lemon_runner (LEMON)")
    else()
        message(STATUS "compete: skipping graph_lemon_runner (lemon/list_graph.h not found; install liblemon-dev)")
    endif()
endif()
