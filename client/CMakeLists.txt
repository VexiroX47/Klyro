cmake_minimum_required(VERSION 3.16)
project(KlyroClient VERSION 1.0.0 LANGUAGES CXX C)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_definitions(NOMINMAX)
endif()

find_package(OpenGL REQUIRED)
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(httplib CONFIG QUIET)
find_package(OpenSSL REQUIRED)
find_path(CGLTF_INCLUDE_DIR NAMES cgltf.h REQUIRED)
find_path(STB_INCLUDE_DIR NAMES stb_image.h REQUIRED)

if(httplib_FOUND)
    set(KLYRO_HTTP_TARGET httplib::httplib)
else()
    find_path(HTTPLIB_INCLUDE_DIR NAMES httplib.h REQUIRED)
    find_library(HTTPLIB_LIBRARY NAMES cpp-httplib REQUIRED)
    find_package(Threads REQUIRED)
    find_package(OpenSSL REQUIRED)
    add_library(KlyroHttplib INTERFACE)
    target_include_directories(KlyroHttplib INTERFACE "${HTTPLIB_INCLUDE_DIR}")
    target_link_libraries(KlyroHttplib INTERFACE
        "${HTTPLIB_LIBRARY}"
        Threads::Threads
        OpenSSL::SSL
        OpenSSL::Crypto
    )
    set(KLYRO_HTTP_TARGET KlyroHttplib)
endif()

file(GLOB_RECURSE KLYRO_CLIENT_SOURCES CONFIGURE_DEPENDS
    "${CMAKE_CURRENT_SOURCE_DIR}/src/*.cpp"
)
list(APPEND KLYRO_CLIENT_SOURCES
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ThirdParty/glad/src/glad.c"
)

if(MSVC)
    add_executable(klyro-client WIN32 ${KLYRO_CLIENT_SOURCES})
    target_link_options(klyro-client PRIVATE /SUBSYSTEM:WINDOWS)
else()
    add_executable(klyro-client ${KLYRO_CLIENT_SOURCES})
endif()
set_target_properties(klyro-client PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_DEBUG "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELEASE "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_RELWITHDEBINFO "${CMAKE_BINARY_DIR}"
    RUNTIME_OUTPUT_DIRECTORY_MINSIZEREL "${CMAKE_BINARY_DIR}"
)
target_compile_features(klyro-client PRIVATE cxx_std_20)
target_include_directories(klyro-client PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ThirdParty/glad/include"
    "${CGLTF_INCLUDE_DIR}"
    "${STB_INCLUDE_DIR}"
)
target_link_libraries(klyro-client PRIVATE
    OpenGL::GL
    glfw
    glm::glm
    ${KLYRO_HTTP_TARGET}
    nlohmann_json::nlohmann_json
    OpenSSL::SSL
    OpenSSL::Crypto
)
if(WIN32)
    target_link_libraries(klyro-client PRIVATE Crypt32)
endif()

add_custom_command(TARGET klyro-client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:klyro-client>/assets"
)

install(TARGETS klyro-client RUNTIME DESTINATION bin)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    DESTINATION bin
)
