# kleene: a linear-time regex engine.
# Build with the presets: cmake --preset debug|release, cmake --build --preset ..., ctest --preset ...
cmake_minimum_required(VERSION 3.25)
project(kleene LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# ---- Third-party ----
# GoogleTest and Google Benchmark are pinned and built from source, so a machine without them works.
include(FetchContent)
set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
set(INSTALL_GTEST OFF CACHE BOOL "" FORCE)
FetchContent_Declare(googletest SYSTEM
    URL https://github.com/google/googletest/archive/refs/tags/v1.18.0.tar.gz)
FetchContent_Declare(googlebenchmark SYSTEM
    URL https://github.com/google/benchmark/archive/refs/tags/v1.10.0.tar.gz)
FetchContent_MakeAvailable(googletest googlebenchmark)

# RE2 and PCRE2 are comparison libraries only. The engine itself never links against them.
find_package(PkgConfig)
if(PkgConfig_FOUND)
    pkg_check_modules(RE2 IMPORTED_TARGET re2)
    pkg_check_modules(PCRE2 IMPORTED_TARGET libpcre2-8)
endif()
if(NOT RE2_FOUND)
    message(STATUS "RE2 not found: skipping the RE2 agreement and differential tests")
endif()
if(NOT PCRE2_FOUND)
    message(STATUS "PCRE2 not found: no PCRE2 comparison")
endif()

# ---- Library ----
add_library(kleene STATIC
    src/backtrack.cpp
    src/compiler.cpp
    src/dfa.cpp
    src/lint.cpp
    src/parser.cpp
    src/pikevm.cpp
    src/regex.cpp
    src/two_pass.cpp)
target_include_directories(kleene PUBLIC include)

# Our own code is held to stricter warnings than the third-party code.
function(kleene_target name)
    target_compile_options(${name} PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
    if(NOT name STREQUAL "kleene")
        target_link_libraries(${name} PRIVATE kleene)
        target_include_directories(${name} PRIVATE src)  # tools and tests look at internals
    endif()
endfunction()
kleene_target(kleene)

# ---- Tools ----
foreach(tool kgrep klint kdump)
    add_executable(${tool} tools/${tool}.cpp)
    kleene_target(${tool})
endforeach()

# ---- Benchmarks ----
if(RE2_FOUND AND PCRE2_FOUND)
    add_library(engines STATIC
        bench/adapters/engine.cpp
        bench/adapters/kleene.cpp
        bench/adapters/pcre2.cpp
        bench/adapters/re2.cpp
        bench/adapters/std_regex.cpp)
    kleene_target(engines)
    target_link_libraries(engines PUBLIC PkgConfig::RE2 PkgConfig::PCRE2)
    target_include_directories(engines PUBLIC bench)

    add_executable(bench bench/bench_normal.cpp bench/bench_compile.cpp)
    kleene_target(bench)
    target_link_libraries(bench PRIVATE engines benchmark::benchmark)

    foreach(name pathological_runner bench_captures bench_threads)
        add_executable(${name} bench/${name}.cpp)
        kleene_target(${name})
        target_link_libraries(${name} PRIVATE engines)
    endforeach()
else()
    message(STATUS "The benchmarks need both RE2 and PCRE2: skipping them")
endif()

# These need no other library.
foreach(name steps many_states bench_find_all)
    add_executable(${name} bench/${name}.cpp)
    kleene_target(${name})
endforeach()

# ---- Tests ----
enable_testing()
include(GoogleTest)
add_executable(tests
    tests/api_test.cpp
    tests/backtrack_test.cpp
    tests/compiler_test.cpp
    tests/dfa_test.cpp
    tests/linear_time_test.cpp
    tests/lint_test.cpp
    tests/parser_test.cpp
    tests/pikevm_test.cpp
    tests/two_pass_test.cpp)
kleene_target(tests)
target_link_libraries(tests PRIVATE GTest::gtest_main)
if(RE2_FOUND)
    target_link_libraries(tests PRIVATE PkgConfig::RE2)
    target_compile_definitions(tests PRIVATE KLEENE_HAVE_RE2)
endif()
gtest_discover_tests(tests)

# Counts allocations by replacing operator new, so it needs a program of its own.
add_executable(allocation_test tests/allocation_test.cpp)
kleene_target(allocation_test)
target_link_libraries(allocation_test PRIVATE GTest::gtest_main)
gtest_discover_tests(allocation_test)

# The differential test is slower, so it has its own label and preset (ctest --preset differential).
if(RE2_FOUND)
    add_executable(differential tests/differential_test.cpp)
    kleene_target(differential)
    target_link_libraries(differential PRIVATE PkgConfig::RE2)
    foreach(seed RANGE 1 8)  # 8 x 25,000 pairs, so that ctest can run them in parallel
        add_test(NAME differential_${seed} COMMAND differential --pairs=25000 --seed=${seed})
        set_tests_properties(differential_${seed} PROPERTIES LABELS differential)
    endforeach()
endif()

# Optional local additions, not part of the repository.
include(${PROJECT_SOURCE_DIR}/local.cmake OPTIONAL)

# The fuzz target (tests/fuzz_engines.cpp) needs clang. Use the preset: cmake --preset fuzz
option(KLEENE_FUZZ "Build the libFuzzer target" OFF)
if(KLEENE_FUZZ)
    add_executable(fuzz_engines tests/fuzz_engines.cpp)
    kleene_target(fuzz_engines)
    target_link_options(fuzz_engines PRIVATE -fsanitize=fuzzer)
endif()
