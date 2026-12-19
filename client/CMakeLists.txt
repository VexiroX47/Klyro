cmake_minimum_required(VERSION 3.16)
project(KlyroClient VERSION 1.0.0 LANGUAGES CXX C)

if(MSVC)
    set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    add_compile_definitions(NOMINMAX)
endif()

find_package(OpenGL REQUIRED)
find_package(glfw3 REQUIRED)
find_package(glm REQUIRED)
find_path(CGLTF_INCLUDE_DIR NAMES cgltf.h REQUIRED)
find_path(STB_INCLUDE_DIR NAMES stb_image.h REQUIRED)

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
target_compile_features(klyro-client PRIVATE cxx_std_20)
target_include_directories(klyro-client PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}/src/ThirdParty/glad/include"
    "${CGLTF_INCLUDE_DIR}"
    "${STB_INCLUDE_DIR}"
)
target_link_libraries(klyro-client PRIVATE OpenGL::GL glfw glm::glm)

add_custom_command(TARGET klyro-client POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_directory
        "${CMAKE_CURRENT_SOURCE_DIR}/assets"
        "$<TARGET_FILE_DIR:klyro-client>/assets"
)

install(TARGETS klyro-client RUNTIME DESTINATION bin)
install(DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/assets"
    DESTINATION bin
)

set(CPACK_GENERATOR "NSIS")
set(CPACK_PACKAGE_NAME "Klyro")
set(CPACK_PACKAGE_VENDOR "Klyro")
set(CPACK_PACKAGE_VERSION "${PROJECT_VERSION}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "Klyro desktop client")
set(CPACK_PACKAGE_EXECUTABLES "klyro-client" "Klyro")
set(CPACK_CREATE_DESKTOP_LINKS "klyro-client")
set(CPACK_NSIS_DISPLAY_NAME "Klyro")
set(CPACK_NSIS_PACKAGE_NAME "Klyro")
set(CPACK_NSIS_MODIFY_PATH OFF)
set(CPACK_NSIS_ENABLE_UNINSTALL_BEFORE_INSTALL ON)
include(CPack)
