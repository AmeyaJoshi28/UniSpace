cmake_minimum_required(VERSION 3.10)
project(UniSpace VERSION 0.1 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

add_compile_options(-Wall -Wextra -Wpedantic)

add_executable(unispace
  src/main.cpp
  src/cli.cpp
  src/util.cpp
  src/workspace_manager.cpp
  src/filesystem_manager.cpp
  src/resource_manager.cpp
  src/process_manager.cpp
)
target_include_directories(unispace PRIVATE include)
