cmake_minimum_required(VERSION 3.27)
project(4B)

set(CMAKE_CXX_STANDARD 14)

include_directories(4B)

add_executable(4B
        4B/bare_file.cpp
        4B/bare_file.h
        4B/benchmark.cpp
        4B/benchmark.h
        4B/driver.cpp
        4B/entry.h
        4B/file_cache.cpp
        4B/file_cache.h)
