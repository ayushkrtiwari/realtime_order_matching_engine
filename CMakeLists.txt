cmake_minimum_required(VERSION 3.16)
project(RealTimeOrderMatchingEngine VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OME_BUILD_TESTS "Build GoogleTest suite" ON)
option(OME_BUILD_BENCHMARKS "Build performance benchmarks" ON)
option(OME_ENABLE_ASAN "Enable AddressSanitizer" OFF)
option(OME_ENABLE_UBSAN "Enable UndefinedBehaviorSanitizer" OFF)
option(OME_ENABLE_NATIVE_OPT "Enable native CPU tuning and LTO in Release" ON)

# Common compiler flags and sanitizer configuration
add_library(ome_compile_options INTERFACE)

if(MSVC)
    target_compile_options(ome_compile_options INTERFACE
        /W4
        /permissive-
        /Zc:__cplusplus
        $<$<CONFIG:Release>:/O2>
    )
    if(OME_ENABLE_ASAN)
        target_compile_options(ome_compile_options INTERFACE /fsanitize=address)
    endif()
else()
    target_compile_options(ome_compile_options INTERFACE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        $<$<CONFIG:Release>:-O3>
    )
    if(OME_ENABLE_NATIVE_OPT AND NOT OME_ENABLE_ASAN AND NOT OME_ENABLE_UBSAN)
        target_compile_options(ome_compile_options INTERFACE
            $<$<CONFIG:Release>:-march=native>
        )
    endif()
    if(OME_ENABLE_ASAN)
        target_compile_options(ome_compile_options INTERFACE -fsanitize=address -fno-omit-frame-pointer)
        target_link_options(ome_compile_options INTERFACE -fsanitize=address)
    endif()
    if(OME_ENABLE_UBSAN)
        target_compile_options(ome_compile_options INTERFACE -fsanitize=undefined -fno-omit-frame-pointer)
        target_link_options(ome_compile_options INTERFACE -fsanitize=undefined)
    endif()
endif()

find_package(Threads REQUIRED)

add_library(ome_core STATIC
    src/std_map_order_book.cpp
    src/pool_order_book.cpp
    src/flat_order_book.cpp
    src/matching_engine.cpp
)

target_include_directories(ome_core
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:include>
)
target_link_libraries(ome_core
    PUBLIC
        Threads::Threads
        ome_compile_options
)

if(OME_BUILD_TESTS)
    include(CTest)
    enable_testing()

    include(FetchContent)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )
    FetchContent_MakeAvailable(googletest)

    add_executable(ome_tests
        tests/test_order_books.cpp
        tests/test_spsc_and_engine.cpp
        tests/test_differential.cpp
    )
    target_link_libraries(ome_tests
        PRIVATE
            ome_core
            GTest::gtest_main
            ome_compile_options
    )

    include(GoogleTest)
    gtest_discover_tests(ome_tests)
endif()

if(OME_BUILD_BENCHMARKS)
    add_executable(ome_benchmarks
        benchmarks/bench_matching.cpp
    )
    target_link_libraries(ome_benchmarks
        PRIVATE
            ome_core
            ome_compile_options
    )
endif()

if(OME_ENABLE_NATIVE_OPT AND NOT OME_ENABLE_ASAN AND NOT OME_ENABLE_UBSAN)
    include(CheckIPOSupported)
    check_ipo_supported(RESULT ome_ipo_supported OUTPUT ome_ipo_error)
    if(ome_ipo_supported)
        set_property(TARGET ome_core PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        if(TARGET ome_benchmarks)
            set_property(TARGET ome_benchmarks PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
        endif()
    endif()
endif()
