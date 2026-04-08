cmake_minimum_required(VERSION 3.14)
project(log-query-engine CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Release build flags — mirrors cargo build --release
# Release build flags — dynamically checks the compiler
if(MSVC)
    add_compile_options(/O2 /W4)
else()
    add_compile_options(-O2 -Wall -Wextra -Wpedantic)
endif()

find_package(Threads REQUIRED)

add_executable(lqe src/main.cpp)
target_include_directories(lqe PRIVATE src)
target_link_libraries(lqe PRIVATE Threads::Threads)

# Optional: sanitizers for debug builds
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
    target_compile_options(lqe PRIVATE -fsanitize=address,thread -g)
    target_link_options(lqe PRIVATE -fsanitize=address,thread)
endif()
