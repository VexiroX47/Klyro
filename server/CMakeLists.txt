cmake_minimum_required(VERSION 3.30)
project(KlyroBackend LANGUAGES CXX)

if(MSVC)
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/std:c++latest>")
else()
    set(CMAKE_CXX_STANDARD 26)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_CXX_EXTENSIONS OFF)
endif()

add_compile_options(
    -Wall
    -Wextra
    -Wpedantic
    -Werror=return-type
    -D_FORTIFY_SOURCE=2
    -fstack-protector-strong
    -fPIE
)
add_link_options(-pie -Wl,-z,relro,-z,now)

find_package(nlohmann_json REQUIRED)
find_package(SQLite3 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

add_executable(klyro-backend src/main.cpp)
target_include_directories(klyro-backend PRIVATE src)
target_link_libraries(klyro-backend
    PRIVATE
    nlohmann_json::nlohmann_json
    SQLite::SQLite3
    OpenSSL::Crypto
    Threads::Threads
    cpp-httplib
)
