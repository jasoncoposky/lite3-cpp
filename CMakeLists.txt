cmake_minimum_required(VERSION 3.20)
project(lite3-cpp)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

option(LITE3CPP_ENABLE_SANITIZERS "Enable AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

option(LITE3CPP_BUILD_TESTS "Build lite3-cpp tests, examples, and benchmarks" OFF)
option(LITE3CPP_BUILD_COMPARE_BENCHMARK "Build head-to-head comparison benchmark (lite3 C, FlexBuffers, yyjson)" OFF)
option(LITE3CPP_DISABLE_OBSERVABILITY "Disable observability features for performance" ON)
set(_morphe_default_use_telos "AUTO")
if(DEFINED MORPHE_USE_TELOS)
    set(_morphe_default_use_telos "${MORPHE_USE_TELOS}")
endif()
set(LITE3CPP_USE_TELOS "${_morphe_default_use_telos}" CACHE STRING "Link verified Telos static library (AUTO|ON|OFF)")
set_property(CACHE LITE3CPP_USE_TELOS PROPERTY STRINGS AUTO ON OFF)
if(DEFINED MORPHE_USE_TELOS AND "${LITE3CPP_USE_TELOS}" STREQUAL "AUTO")
    set(_lite3_effective_use_telos "${MORPHE_USE_TELOS}")
else()
    set(_lite3_effective_use_telos "${LITE3CPP_USE_TELOS}")
endif()

set(_morphe_default_yyjson_dir "")
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../../yyjson/src/yyjson.c")
    set(_morphe_default_yyjson_dir "${CMAKE_CURRENT_SOURCE_DIR}/../../yyjson")
elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/../yyjson/src/yyjson.c")
    set(_morphe_default_yyjson_dir "${CMAKE_CURRENT_SOURCE_DIR}/../yyjson")
endif()
set(YYJSON_DIR "${_morphe_default_yyjson_dir}" CACHE PATH
    "Optional path to local yyjson checkout (falls back to FetchContent if absent)")

set(_morphe_yyjson_src "")
if(NOT "${YYJSON_DIR}" STREQUAL "")
    if(EXISTS "${YYJSON_DIR}/src/yyjson.c")
        set(_morphe_yyjson_src "${YYJSON_DIR}/src")
    elseif(EXISTS "${YYJSON_DIR}/yyjson.c")
        set(_morphe_yyjson_src "${YYJSON_DIR}")
    endif()
endif()

if(_morphe_yyjson_src AND EXISTS "${_morphe_yyjson_src}/yyjson.c")
    message(STATUS "lite3-cpp: using local yyjson (${_morphe_yyjson_src})")
else()
    if(NOT "${YYJSON_DIR}" STREQUAL "")
        message(WARNING "lite3-cpp: YYJSON_DIR='${YYJSON_DIR}' does not contain yyjson.c; falling back to FetchContent")
    endif()
    message(STATUS "lite3-cpp: local yyjson not found; fetching yyjson 0.10.0 via FetchContent")
    include(FetchContent)
    FetchContent_Declare(
        morphe_yyjson
        GIT_REPOSITORY https://github.com/ibireme/yyjson.git
        GIT_TAG 0.10.0
        GIT_SHALLOW TRUE
        SOURCE_SUBDIR src
    )
    FetchContent_MakeAvailable(morphe_yyjson)
    set(_morphe_yyjson_src "${morphe_yyjson_SOURCE_DIR}/src")
endif()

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
    ${_morphe_yyjson_src}/yyjson.c
)
add_library(morphe ALIAS lite3-cpp)
add_library(morphe::morphe ALIAS lite3-cpp)

target_include_directories(lite3-cpp PUBLIC 
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
    $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include/utils>
    $<BUILD_INTERFACE:${_morphe_yyjson_src}>
)

if(LITE3CPP_DISABLE_OBSERVABILITY)
    target_compile_definitions(lite3-cpp PUBLIC LITE3CPP_DISABLE_OBSERVABILITY)
endif()

string(TOUPPER "${_lite3_effective_use_telos}" _lite3_telos_mode)
set(_lite3_enable_telos FALSE)
if(_lite3_telos_mode STREQUAL "OFF" OR _lite3_telos_mode STREQUAL "FALSE" OR _lite3_telos_mode STREQUAL "0" OR _lite3_telos_mode STREQUAL "NO")
    set(_lite3_enable_telos FALSE)
elseif(_lite3_telos_mode STREQUAL "ON" OR _lite3_telos_mode STREQUAL "TRUE" OR _lite3_telos_mode STREQUAL "1" OR _lite3_telos_mode STREQUAL "YES" OR _lite3_telos_mode STREQUAL "AUTO")
    if(DEFINED ENV{TELOS_ROOT} AND NOT "$ENV{TELOS_ROOT}" STREQUAL "")
        set(_default_telos_root "$ENV{TELOS_ROOT}")
    else()
        set(_default_telos_root "${CMAKE_CURRENT_SOURCE_DIR}/../../project_telos")
    endif()
    set(TELOS_ROOT "${_default_telos_root}" CACHE PATH
        "Path to project_telos repository containing cmake/TelosMacros.cmake")
    set(_lite3_telos_macros "${TELOS_ROOT}/cmake/TelosMacros.cmake")
    set(_lite3_telos_bin_found FALSE)
    if(DEFINED TELOS_BIN AND EXISTS "${TELOS_BIN}" AND NOT IS_DIRECTORY "${TELOS_BIN}")
        set(_lite3_telos_bin_found TRUE)
    elseif(EXISTS "${TELOS_ROOT}/build/telos" AND NOT IS_DIRECTORY "${TELOS_ROOT}/build/telos")
        set(_lite3_telos_bin_found TRUE)
    else()
        find_program(_lite3_telos_in_path NAMES telos)
        if(_lite3_telos_in_path)
            set(_lite3_telos_bin_found TRUE)
        endif()
        unset(_lite3_telos_in_path CACHE)
    endif()
    if(_lite3_telos_mode STREQUAL "AUTO")
        if(EXISTS "${_lite3_telos_macros}" AND _lite3_telos_bin_found)
            set(_lite3_enable_telos TRUE)
            message(STATUS "lite3-cpp: LITE3CPP_USE_TELOS=AUTO enabled verified Telos Waves 1-4 core (${TELOS_ROOT})")
        else()
            set(_lite3_enable_telos FALSE)
            message(STATUS "lite3-cpp: LITE3CPP_USE_TELOS=AUTO could not find TelosMacros.cmake + telos binary; using C++ legacy fallback")
        endif()
    else()
        if(NOT EXISTS "${_lite3_telos_macros}")
            message(FATAL_ERROR
                "LITE3CPP_USE_TELOS=ON requires TelosMacros.cmake, but '${_lite3_telos_macros}' was not found. "
                "Set -DTELOS_ROOT=<path_to_project_telos> or disable with -DLITE3CPP_USE_TELOS=OFF.")
        endif()
        set(_lite3_enable_telos TRUE)
    endif()
else()
    message(FATAL_ERROR "Invalid LITE3CPP_USE_TELOS='${LITE3CPP_USE_TELOS}'; expected AUTO, ON, or OFF.")
endif()

if(_lite3_enable_telos)
    include("${_lite3_telos_macros}")
    telos_add_library(lite3_telos
        WORKSPACE "${CMAKE_CURRENT_SOURCE_DIR}/telos"
        OPT O3
        LTO
    )
    target_link_libraries(lite3-cpp PRIVATE lite3_telos)
    target_compile_definitions(lite3-cpp PRIVATE LITE3CPP_USE_TELOS=1)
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
    if(_lite3_enable_telos)
        target_link_libraries(lite3-cpp_test PRIVATE lite3_telos)
        target_compile_definitions(lite3-cpp_test PRIVATE LITE3CPP_USE_TELOS=1)
    endif()
    add_test(NAME lite3-cpp_test COMMAND lite3-cpp_test)

    if(_lite3_enable_telos)
        add_executable(test_telos_differential
            test/test_telos_differential.cpp
        )
        target_link_libraries(test_telos_differential PRIVATE lite3-cpp lite3_telos gtest_main)
        target_compile_definitions(test_telos_differential PRIVATE LITE3CPP_USE_TELOS=1)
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
        ${_morphe_yyjson_src}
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