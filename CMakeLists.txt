cmake_minimum_required(VERSION 3.20)
project(sura_server LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(SURA_ENABLE_BLAS "Build the optional ggml BLAS CPU backend" ON)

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

message(STATUS "sura-server native runtime core enabled; WebSocket service is not implemented yet")
