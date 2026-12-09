cmake_minimum_required(VERSION 3.25)

project(StegoVault
    VERSION 0.1.0
    DESCRIPTION "Secure image steganography toolkit"
    LANGUAGES CXX
)

option(STEGOVAULT_BUILD_TESTING "Build StegoVault tests" ON)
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
if(STEGOVAULT_BUILD_TESTING)
    add_executable(stegovault_foundation_tests tests/foundation_tests.cpp)
    target_compile_features(stegovault_foundation_tests PRIVATE cxx_std_20)
    target_compile_options(stegovault_foundation_tests PRIVATE
        -Wall -Wextra -Wpedantic -Wconversion -Wsign-conversion
    )
    add_test(NAME foundation COMMAND stegovault_foundation_tests)
endif()
