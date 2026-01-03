cmake_minimum_required(VERSION 3.20)
project(custom_allocator VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Export compile_commands.json for IntelliSense / clangd.
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

add_compile_options(-Wall -Wextra -Wpedantic)

add_library(allocator STATIC
  src/allocator.cpp
)
target_include_directories(allocator PUBLIC include)

add_executable(stress_test
  tests/stress_test.cpp
)
target_link_libraries(stress_test PRIVATE allocator)
