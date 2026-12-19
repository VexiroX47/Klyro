cmake_minimum_required(VERSION 3.16)
project(KlyroBackend LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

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
