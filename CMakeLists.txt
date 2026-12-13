cmake_minimum_required(VERSION 3.25)

project(StegoVault
    VERSION 0.1.0
    DESCRIPTION "Secure image steganography toolkit"
    LANGUAGES CXX
)

option(STEGOVAULT_BUILD_TESTING "Build StegoVault tests" ON)
option(STEGOVAULT_BUILD_BENCHMARKS "Build Google Benchmark targets" ON)
option(STEGOVAULT_BUILD_FUZZERS "Build libFuzzer targets (Clang only)" OFF)
set(STEGOVAULT_SANITIZER "" CACHE STRING "Sanitizer to enable (address or thread)")
set_property(CACHE STEGOVAULT_SANITIZER PROPERTY STRINGS "" address thread)

if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
    message(FATAL_ERROR "StegoVault supports GCC and Clang toolchains.")
endif()

if(STEGOVAULT_SANITIZER)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang|AppleClang")
        message(FATAL_ERROR "Sanitizers require GCC or Clang.")
    endif()

    if(STEGOVAULT_SANITIZER STREQUAL "address")
        add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer)
        add_link_options(-fsanitize=address,undefined)
    elseif(STEGOVAULT_SANITIZER STREQUAL "thread")
        add_compile_options(-fsanitize=thread -fno-omit-frame-pointer)
        add_link_options(-fsanitize=thread)
    else()
        message(FATAL_ERROR "Unknown sanitizer: ${STEGOVAULT_SANITIZER}")
    endif()
endif()

include(CTest)
find_package(PNG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(Drogon CONFIG REQUIRED)
find_package(OpenSSL REQUIRED COMPONENTS Crypto)
find_package(unofficial-sodium CONFIG QUIET)
if(TARGET unofficial-sodium::sodium)
    set(STEGOVAULT_SODIUM_TARGET unofficial-sodium::sodium)
else()
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(SODIUM REQUIRED IMPORTED_TARGET libsodium)
    set(STEGOVAULT_SODIUM_TARGET PkgConfig::SODIUM)
endif()
find_package(CLI11 CONFIG QUIET)
if(NOT TARGET CLI11::CLI11)
    find_path(CLI11_INCLUDE_DIR CLI/CLI.hpp REQUIRED)
    add_library(stegovault_cli11 INTERFACE)
    target_include_directories(stegovault_cli11 INTERFACE "${CLI11_INCLUDE_DIR}")
    add_library(CLI11::CLI11 ALIAS stegovault_cli11)
endif()

add_library(stegovault_core
    core/src/bmp.cpp
    core/src/compress.cpp
    core/src/crypto.cpp
    core/src/image.cpp
    core/src/metrics.cpp
    core/src/payload.cpp
    core/src/placement.cpp
    core/src/png.cpp
)
add_library(StegoVault::core ALIAS stegovault_core)
target_include_directories(stegovault_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/core/include>
)
target_compile_features(stegovault_core PUBLIC cxx_std_20)
target_link_libraries(stegovault_core
    PUBLIC
        PNG::PNG
        ZLIB::ZLIB
        ${STEGOVAULT_SODIUM_TARGET}
)
target_compile_options(stegovault_core PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
)
if(STEGOVAULT_BUILD_FUZZERS)
    target_compile_options(stegovault_core PRIVATE -fsanitize=fuzzer-no-link,address,undefined)
endif()

add_executable(stegovault cli/main.cpp)
target_compile_features(stegovault PRIVATE cxx_std_20)
target_link_libraries(stegovault PRIVATE StegoVault::core CLI11::CLI11)
target_compile_options(stegovault PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
)

add_library(stegovault_auth api/src/util/auth.cpp)
target_include_directories(stegovault_auth PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/api/src")
target_compile_features(stegovault_auth PUBLIC cxx_std_20)
target_link_libraries(stegovault_auth
    PUBLIC
        Drogon::Drogon
        OpenSSL::Crypto
        ${STEGOVAULT_SODIUM_TARGET}
)
target_compile_options(stegovault_auth PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
)

add_executable(stegovault_api api/src/main.cpp)
target_compile_features(stegovault_api PRIVATE cxx_std_20)
target_link_libraries(stegovault_api
    PRIVATE
        StegoVault::core
        stegovault_auth
        Drogon::Drogon
        ${STEGOVAULT_SODIUM_TARGET}
)
target_compile_definitions(stegovault_api PRIVATE
    STEGOVAULT_DEFAULT_MIGRATIONS_DIR="${CMAKE_CURRENT_SOURCE_DIR}/api/migrations"
)
target_compile_options(stegovault_api PRIVATE
    -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
)

if(STEGOVAULT_BUILD_TESTING)
    find_package(GTest CONFIG REQUIRED)
    find_package(Python3 COMPONENTS Interpreter REQUIRED)

    add_executable(stegovault_foundation_tests tests/foundation_tests.cpp)
    target_compile_features(stegovault_foundation_tests PRIVATE cxx_std_20)
    target_compile_options(stegovault_foundation_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
    add_test(NAME foundation COMMAND stegovault_foundation_tests)

    add_executable(stegovault_core_tests core/tests/core_tests.cpp)
    target_compile_features(stegovault_core_tests PRIVATE cxx_std_20)
    target_link_libraries(stegovault_core_tests PRIVATE StegoVault::core GTest::gtest)
    target_compile_options(stegovault_core_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
    add_test(NAME core COMMAND stegovault_core_tests)
    add_executable(stegovault_api_auth_tests api/tests/auth_tests.cpp)
    target_compile_features(stegovault_api_auth_tests PRIVATE cxx_std_20)
    target_link_libraries(stegovault_api_auth_tests PRIVATE stegovault_auth GTest::gtest)
    target_compile_options(stegovault_api_auth_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
    add_test(NAME api_auth COMMAND stegovault_api_auth_tests)
    add_test(
        NAME cli_round_trip
        COMMAND
            "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/cli_round_trip.py"
            "$<TARGET_FILE:stegovault>"
            "${CMAKE_CURRENT_BINARY_DIR}/cli-e2e"
    )
endif()

if(STEGOVAULT_BUILD_BENCHMARKS)
    find_package(benchmark CONFIG REQUIRED)
    add_executable(stegovault_bench core/bench/core_bench.cpp)
    target_compile_features(stegovault_bench PRIVATE cxx_std_20)
    target_link_libraries(stegovault_bench PRIVATE StegoVault::core benchmark::benchmark)
endif()

if(STEGOVAULT_BUILD_FUZZERS)
    if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
        message(FATAL_ERROR "STEGOVAULT_BUILD_FUZZERS requires Clang/libFuzzer.")
    endif()
    add_executable(stegovault_bmp_fuzz core/fuzz/bmp_parser_fuzz.cpp)
    target_compile_features(stegovault_bmp_fuzz PRIVATE cxx_std_20)
    target_link_libraries(stegovault_bmp_fuzz PRIVATE StegoVault::core)
    target_compile_options(stegovault_bmp_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(stegovault_bmp_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    add_executable(stegovault_payload_fuzz core/fuzz/payload_parser_fuzz.cpp)
    target_compile_features(stegovault_payload_fuzz PRIVATE cxx_std_20)
    target_link_libraries(stegovault_payload_fuzz PRIVATE StegoVault::core)
    target_compile_options(stegovault_payload_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
    target_link_options(stegovault_payload_fuzz PRIVATE -fsanitize=fuzzer,address,undefined)
endif()
