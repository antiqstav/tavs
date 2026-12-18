cmake_minimum_required(VERSION 3.25)

# Use /Z7 (embedded debug info) instead of /Zi + mspdbsrv.exe for clean parallel Ninja builds.
if (POLICY CMP0141)
    cmake_policy(SET CMP0141 NEW)
    set(CMAKE_MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,RelWithDebInfo>:Embedded>")
endif()

project(tavs VERSION 3.0.0 LANGUAGES CXX)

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
    src/native/jit_x64.cpp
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
set_target_properties(tavs_core PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Versioned C embedding ABI shared library (tavs_c.dll / libtavs_c.so).
add_library(tavs_c SHARED
    src/ffi/tavs_c.cpp
)
target_include_directories(tavs_c
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)
target_compile_definitions(tavs_c PRIVATE TAVS_C_BUILD_DLL)
target_link_libraries(tavs_c PRIVATE tavs_core tavs_warnings)
set_target_properties(tavs_c PROPERTIES
    CXX_VISIBILITY_PRESET hidden
    VISIBILITY_INLINES_HIDDEN ON
)

# C++ host financial embedding demonstration linking only the C ABI.
add_executable(tavs_host_cpp
    examples/host_cpp/portfolio_host.cpp
)
target_link_libraries(tavs_host_cpp PRIVATE tavs_c tavs_warnings)
target_compile_definitions(tavs_host_cpp PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

# CLI executable: thin user-facing entry point over tavs_core.
add_executable(tavs
    src/cli/main.cpp
)
target_link_libraries(tavs PRIVATE tavs_core tavs_warnings)

# Repeatable benchmark harnesses (run in Release builds).
add_executable(tavs_bench
    benchmarks/bench_runner.cpp
)
target_link_libraries(tavs_bench PRIVATE tavs_core tavs_warnings)
target_compile_definitions(tavs_bench PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

add_executable(tavs_finance_bench
    benchmarks/finance_bench.cpp
)
target_link_libraries(tavs_finance_bench PRIVATE tavs_c tavs_core tavs_warnings)
target_compile_definitions(tavs_finance_bench PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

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

    add_executable(tavs_financial_tests tests/financial_tests.cpp)
    target_link_libraries(tavs_financial_tests PRIVATE tavs_core tavs_warnings)
    target_compile_definitions(tavs_financial_tests PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tavs_financial_tests COMMAND tavs_financial_tests)

    add_executable(tavs_jit_and_ffi_tests tests/jit_and_ffi_tests.cpp)
    target_link_libraries(tavs_jit_and_ffi_tests PRIVATE tavs_core tavs_c tavs_warnings)
    target_compile_definitions(tavs_jit_and_ffi_tests PRIVATE TAVS_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME tavs_jit_and_ffi_tests COMMAND tavs_jit_and_ffi_tests)

    find_package(Python3 COMPONENTS Interpreter QUIET)
    if (Python3_FOUND)
        add_test(
            NAME tavs_python_binding_tests
            COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_python_binding.py $<TARGET_FILE:tavs_c>
        )
    endif()
endif()
