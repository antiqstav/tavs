cmake_minimum_required(VERSION 3.25)

# Use /Z7 (embedded debug info) instead of /Zi + mspdbsrv.exe for clean parallel Ninja builds.
if (POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()

project(tavs VERSION 2.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Shared compiler warning settings for all Tavs targets.
add_library(tavs_warnings INTERFACE)
if (MSVC)
    target_compile_options(tavs_warnings INTERFACE /W4 /permissive- /utf-8)
else()
    target_compile_options(tavs_warnings INTERFACE -Wall -Wextra -Wpedantic)
endif()

# Core library: common, frontend, bytecode, optimizer, verifier, heap/GC, debugger, and VM.
add_library(tavs_core STATIC
    src/common/source.cpp
    src/common/diagnostic.cpp
    src/bytecode/constant.cpp
    src/bytecode/opcode.cpp
    src/bytecode/chunk.cpp
    src/bytecode/disassembler.cpp
    src/bytecode/optimizer.cpp
    src/bytecode/serializer.cpp
    src/bytecode/verifier.cpp
    src/vm/heap.cpp
    src/vm/value.cpp
    src/vm/vm.cpp
    src/vm/debugger.cpp
    src/frontend/lexer.cpp
    src/frontend/ast.cpp
    src/frontend/parser.cpp
    src/frontend/checker.cpp
    src/frontend/compiler.cpp
)

target_include_directories(tavs_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(tavs_core PRIVATE tavs_warnings)

# CLI executable: thin user-facing entry point over tavs_core.
add_executable(tavs
    src/cli/main.cpp
)
target_link_libraries(tavs PRIVATE tavs_core tavs_warnings)

# Repeatable benchmark harness (run in Release builds).
add_executable(tavs_bench
    benchmarks/bench_runner.cpp
)
target_link_libraries(tavs_bench PRIVATE tavs_core tavs_warnings)
target_compile_definitions(tavs_bench PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# Unit, integration, differential, fuzz, GC, optimizer, and debugger tests registered with CTest.
include(CTest)
if (BUILD_TESTING)
    add_executable(tavs_m0_tests tests/m0_smoke_tests.cpp)
    target_link_libraries(tavs_m0_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_m0_tests COMMAND tavs_m0_tests)

    add_executable(tavs_vm_tests tests/vm_tests.cpp)
    target_link_libraries(tavs_vm_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_vm_tests COMMAND tavs_vm_tests)

    add_executable(tavs_checker_tests tests/checker_tests.cpp)
    target_link_libraries(tavs_checker_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_checker_tests COMMAND tavs_checker_tests)

    add_executable(tavs_compiler_tests tests/compiler_tests.cpp)
    target_link_libraries(tavs_compiler_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_compiler_tests COMMAND tavs_compiler_tests)

    add_executable(tavs_bytecode_tests tests/bytecode_tests.cpp)
    target_link_libraries(tavs_bytecode_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_bytecode_tests COMMAND tavs_bytecode_tests)

    add_executable(tavs_e2e_tests tests/e2e_tests.cpp)
    target_link_libraries(tavs_e2e_tests PRIVATE tavs_core tavs_warnings)
    target_compile_definitions(tavs_e2e_tests PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tavs_e2e_tests COMMAND tavs_e2e_tests)

    add_executable(tavs_diff_and_fuzz_tests tests/diff_and_fuzz_tests.cpp)
    target_link_libraries(tavs_diff_and_fuzz_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_diff_and_fuzz_tests COMMAND tavs_diff_and_fuzz_tests)

    add_executable(tavs_m8_tests tests/m8_extensions_tests.cpp)
    target_link_libraries(tavs_m8_tests PRIVATE tavs_core tavs_warnings)
    add_test(NAME tavs_m8_tests COMMAND tavs_m8_tests)
endif()
