cmake_minimum_required(VERSION 3.10)
project(lite3-cpp)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LITE3CPP_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

option(LITE3CPP_BUILD_TESTS "Build lite3-cpp tests, examples, and benchmarks" OFF)
option(LITE3CPP_BUILD_COMPARE_BENCHMARK "Build head-to-head comparison benchmark (lite3 C, FlexBuffers, yyjson)" OFF)
option(LITE3CPP_DISABLE_OBSERVABILITY "Disable observability features for performance" ON)
option(LITE3CPP_USE_TELOS "Link verified Telos static library (Waves 1-4)" ON)

add_library(lite3-cpp STATIC
    src/buffer.cpp
    src/iterator.cpp
    src/json.cpp
    src/node.cpp
    src/value.cpp
    src/document.cpp
    src/object.cpp
    src/array.cpp
    src/utils/hash.cpp
    src/utils/hex.cpp
    src/observability.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/../../yyjson/src/yyjson.c
)

target_include_directories(lite3-cpp PUBLIC 
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/utils>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/../../yyjson/src>
)

if(LITE3CPP_DISABLE_OBSERVABILITY)
    target_compile_definitions(lite3-cpp PUBLIC LITE3CPP_DISABLE_OBSERVABILITY)
endif()

if(LITE3CPP_USE_TELOS)
    if(DEFINED ENV{TELOS_ROOT} AND NOT "$ENV{TELOS_ROOT}" STREQUAL "")
        set(_default_telos_root "$ENV{TELOS_ROOT}")
    else()
        set(_default_telos_root "${CMAKE_CURRENT_SOURCE_DIR}/../../project_telos")
    endif()
    set(TELOS_ROOT "${_default_telos_root}" CACHE PATH
        "Path to project_telos repository containing cmake/TelosMacros.cmake")
    set(_lite3_telos_macros "${TELOS_ROOT}/cmake/TelosMacros.cmake")
    if(NOT EXISTS "${_lite3_telos_macros}")
        message(FATAL_ERROR
            "LITE3CPP_USE_TELOS=ON requires TelosMacros.cmake, but '${_lite3_telos_macros}' was not found. "
            "Set -DTELOS_ROOT=<path_to_project_telos> or disable with -DLITE3CPP_USE_TELOS=OFF.")
    endif()
    include("${_lite3_telos_macros}")
    telos_add_library(lite3_telos
        WORKSPACE "${CMAKE_CURRENT_SOURCE_DIR}/telos"
        OPT O2
    )
    target_link_libraries(lite3-cpp PUBLIC lite3_telos)
    target_compile_definitions(lite3-cpp PUBLIC LITE3CPP_USE_TELOS=1)
endif()

if(NOT MSVC)
    target_compile_options(lite3-cpp PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall;-Wextra>)
    if(LITE3CPP_ENABLE_SANITIZERS)
        target_compile_options(lite3-cpp PUBLIC -fsanitize=address,undefined -fno-omit-frame-pointer)
        target_link_options(lite3-cpp PUBLIC -fsanitize=address,undefined)
    endif()
endif()

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR OR LITE3CPP_BUILD_TESTS)
    enable_testing()
    include(FetchContent)
    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)
    FetchContent_Declare(
      gtest
      GIT_REPOSITORY https://github.com/google/googletest.git
      GIT_TAG v1.17.0
    )
    FetchContent_MakeAvailable(gtest)

    add_executable(lite3-cpp_test
        test/test_buffer_operations.cpp
        test/test_json.cpp
        test/test_observability.cpp
        test/test_modern_api.cpp
        test/test_telos_wave1_parity.cpp
    )
    target_link_libraries(lite3-cpp_test PRIVATE lite3-cpp gtest_main)
    add_test(NAME lite3-cpp_test COMMAND lite3-cpp_test)

    if(LITE3CPP_USE_TELOS)
        add_executable(test_telos_differential
            test/test_telos_differential.cpp
        )
        target_link_libraries(test_telos_differential PRIVATE lite3-cpp gtest_main)
        add_test(NAME test_telos_differential COMMAND test_telos_differential)
    endif()

    add_executable(observability_example examples/observability_example.cpp)
    target_link_libraries(observability_example PRIVATE lite3-cpp)

    add_executable(lite3-cpp_benchmark benchmark/benchmark.cpp)
    target_link_libraries(lite3-cpp_benchmark PRIVATE lite3-cpp)
endif()

if(LITE3CPP_BUILD_COMPARE_BENCHMARK)
    include(FetchContent)

    FetchContent_Declare(
        lite3_c
        GIT_REPOSITORY https://github.com/fastserial/lite3.git
        GIT_TAG v1.1.0
        GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(lite3_c)
    if(NOT lite3_c_POPULATED)
        FetchContent_Populate(lite3_c)
    endif()

    FetchContent_Declare(
        flatbuffers_hdrs
        GIT_REPOSITORY https://github.com/google/flatbuffers.git
        GIT_TAG v25.2.10
        GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(flatbuffers_hdrs)
    if(NOT flatbuffers_hdrs_POPULATED)
        FetchContent_Populate(flatbuffers_hdrs)
    endif()

    FetchContent_Declare(
        simdjson_src
        GIT_REPOSITORY https://github.com/simdjson/simdjson.git
        GIT_TAG v4.6.9
        GIT_SHALLOW TRUE
    )
    FetchContent_GetProperties(simdjson_src)
    if(NOT simdjson_src_POPULATED)
        FetchContent_Populate(simdjson_src)
    endif()

    FetchContent_Declare(
        velocypack_dep
        GIT_REPOSITORY https://github.com/arangodb/velocypack.git
        GIT_TAG main
        GIT_SHALLOW TRUE
    )
    set(BuildVelocyPackExamples OFF CACHE BOOL "" FORCE)
    set(BuildTests OFF CACHE BOOL "" FORCE)
    set(BuildTools OFF CACHE BOOL "" FORCE)
    FetchContent_MakeAvailable(velocypack_dep)

    add_library(simdjson_ref STATIC
        ${simdjson_src_SOURCE_DIR}/singleheader/simdjson.cpp
    )
    target_include_directories(simdjson_ref PUBLIC
        ${simdjson_src_SOURCE_DIR}/singleheader
    )

    file(GLOB LITE3_C_B64_SRCS "${lite3_c_SOURCE_DIR}/lib/nibble_base64/*.c")
    add_library(lite3_c_ref STATIC
        ${lite3_c_SOURCE_DIR}/src/lite3.c
        ${lite3_c_SOURCE_DIR}/src/ctx_api.c
        ${lite3_c_SOURCE_DIR}/src/debug.c
        ${lite3_c_SOURCE_DIR}/src/json_dec.c
        ${lite3_c_SOURCE_DIR}/src/json_enc.c
        ${LITE3_C_B64_SRCS}
    )
    target_include_directories(lite3_c_ref PUBLIC
        ${lite3_c_SOURCE_DIR}/include
    )
    target_include_directories(lite3_c_ref PRIVATE
        ${lite3_c_SOURCE_DIR}/lib
        ${CMAKE_CURRENT_SOURCE_DIR}/../../yyjson/src
    )

    add_executable(lite3-cpp_compare_benchmark
        benchmark/compare_benchmark.cpp
        ${flatbuffers_hdrs_SOURCE_DIR}/src/util.cpp
    )
    target_link_libraries(lite3-cpp_compare_benchmark PRIVATE
        lite3-cpp
        lite3_c_ref
        simdjson_ref
        velocypack
    )
    target_include_directories(lite3-cpp_compare_benchmark PRIVATE
        ${flatbuffers_hdrs_SOURCE_DIR}/include
    )
endif()