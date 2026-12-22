cmake_minimum_required(VERSION 3.30)
project(Klyro LANGUAGES CXX)

if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/std:c++latest>")
else()
    set(CMAKE_CXX_STANDARD 26)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

option(BUILD_CLIENT "Build the Klyro client" OFF)

add_subdirectory(server)

if(BUILD_CLIENT)
    add_subdirectory(client)
endif()
