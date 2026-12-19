cmake_minimum_required(VERSION 3.16)
project(Klyro LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(BUILD_CLIENT "Build the Klyro client" OFF)

add_subdirectory(server)

if(BUILD_CLIENT)
    add_subdirectory(client)
endif()
