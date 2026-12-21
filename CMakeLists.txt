# Build the CPU-native engine, server executable, and focused protocol checks.
cmake_minimum_required(VERSION 3.20)
include(cmake/SelectCompiler.cmake)
project(sura_server LANGUAGES C CXX)

if(sura_compiler_id AND
   (NOT CMAKE_C_COMPILER_ID STREQUAL sura_compiler_id OR
    NOT CMAKE_CXX_COMPILER_ID STREQUAL sura_compiler_id))
    message(FATAL_ERROR
        "SURA_COMPILER=${SURA_COMPILER} expects ${sura_compiler_id} for both languages, "
        "but CMake selected ${CMAKE_C_COMPILER_ID} and ${CMAKE_CXX_COMPILER_ID}. "
        "Use a fresh build directory and matching C and C++ compilers.")
endif()

include(CTest)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SURA_ENABLE_BLAS "Build the optional ggml BLAS CPU backend" ON)
find_package(Boost 1.75 REQUIRED COMPONENTS system json)
find_package(Threads REQUIRED)

# The runtime core uses qwentts.cpp directly. No source or runtime dependency
# on the parent Sura Python application is introduced.
add_subdirectory(third_party/qwentts.cpp)

add_library(sura-runtime STATIC src/runtime.cpp)
target_include_directories(sura-runtime
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/third_party/qwentts.cpp/src
)
target_link_libraries(sura-runtime PUBLIC qwen-core)
target_compile_features(sura-runtime PUBLIC cxx_std_17)

add_library(sura-protocol-core STATIC src/protocol_core.cpp)
target_include_directories(sura-protocol-core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_compile_features(sura-protocol-core PUBLIC cxx_std_17)

add_library(sura-assets STATIC
    src/audio/wav.cpp
    src/persona/catalog.cpp
    src/persona/cache.cpp
    src/protocol/audio_framing.cpp
)
target_include_directories(sura-assets PUBLIC src include)
target_link_libraries(sura-assets PRIVATE Boost::json)

add_executable(sura-server
    src/main.cpp
    src/config/config.cpp
    src/persona/refresh.cpp
    src/server/debug.cpp
    src/server/documents.cpp
    src/server/http_session.cpp
    src/server/messages.cpp
    src/server/startup.cpp
    src/server/turn_executor.cpp
    src/server/websocket_session.cpp
)
target_link_libraries(sura-server PRIVATE sura-assets sura-runtime sura-protocol-core Boost::system Boost::json)
target_compile_features(sura-server PRIVATE cxx_std_17)
if(SURA_ENABLE_BLAS)
    target_compile_definitions(sura-server PRIVATE SURA_SERVER_HAS_BLAS=1)
else()
    target_compile_definitions(sura-server PRIVATE SURA_SERVER_HAS_BLAS=0)
endif()
target_compile_definitions(sura-server PRIVATE SURA_SERVER_BLAS_VENDOR="${GGML_BLAS_VENDOR}")

if(BUILD_TESTING)
    add_executable(test-protocol-core tests/test-protocol-core.cpp)
    target_link_libraries(test-protocol-core PRIVATE sura-protocol-core)
    add_test(NAME protocol-core COMMAND test-protocol-core)
    add_executable(test-admission tests/test-admission.cpp)
    target_link_libraries(test-admission PRIVATE sura-protocol-core Threads::Threads)
    add_test(NAME admission COMMAND test-admission)

    add_executable(test-assets tests/test-assets.cpp)
    target_link_libraries(test-assets PRIVATE sura-assets)
    add_test(NAME assets COMMAND test-assets ${CMAKE_CURRENT_SOURCE_DIR}/personas/default/neutral.wav)
    add_executable(test-framing tests/test-framing.cpp)
    target_link_libraries(test-framing PRIVATE sura-assets)
    add_test(NAME framing COMMAND test-framing)

    add_executable(test-runtime tests/test-runtime.cpp)
    target_link_libraries(test-runtime PRIVATE sura-runtime)
    add_test(NAME runtime COMMAND test-runtime)

    find_package(Python3 QUIET COMPONENTS Interpreter)
    if(Python3_Interpreter_FOUND)
        add_test(NAME server-loopback COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/tests/test-server.py $<TARGET_FILE:sura-server>)
        set_tests_properties(server-loopback PROPERTIES TIMEOUT 45 LABELS integration)
    endif()
endif()

message(STATUS "sura-server native runtime and WebSocket service targets enabled")

include(cmake/DeveloperTools.cmake)

# Rust is opt-in. Both executables share this build's qwen-core and ggml.
option(SURA_BUILD_RUST_EXPERIMENT "Build the Rust native adapter experiment" OFF)
if(SURA_BUILD_RUST_EXPERIMENT)
    find_program(SURA_CARGO cargo REQUIRED)
    set(rust_source "${CMAKE_CURRENT_SOURCE_DIR}/sura-server-rust")
    set(rust_target "${CMAKE_CURRENT_BINARY_DIR}/cargo")
    file(GLOB_RECURSE rust_inputs CONFIGURE_DEPENDS "${rust_source}/src/*.rs")
    add_custom_command(
        OUTPUT "${rust_target}/release/libsura_server_rust.a"
        COMMAND "${CMAKE_COMMAND}" -E env "CARGO_TARGET_DIR=${rust_target}"
            "${SURA_CARGO}" build --release --locked --offline
            --manifest-path "${rust_source}/Cargo.toml"
        DEPENDS ${rust_inputs} "${rust_source}/Cargo.toml" "${rust_source}/Cargo.lock"
        VERBATIM)
    add_custom_target(sura-rust-library DEPENDS "${rust_target}/release/libsura_server_rust.a")
    add_executable(sura-rust-native sura-server-rust/entry.cpp sura-server-rust/native.cpp)
    add_dependencies(sura-rust-native sura-rust-library)
    target_link_libraries(sura-rust-native PRIVATE
        "${rust_target}/release/libsura_server_rust.a" qwen-core Threads::Threads ${CMAKE_DL_LIBS} m)
    if(BUILD_TESTING AND Python3_Interpreter_FOUND)
        add_test(NAME rust-server-loopback COMMAND "${Python3_EXECUTABLE}"
            "${CMAKE_CURRENT_SOURCE_DIR}/tests/test-rust-server.py" $<TARGET_FILE:sura-rust-native>)
    endif()
endif()
