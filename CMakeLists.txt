cmake_minimum_required(VERSION 3.14)
project(TinyVS VERSION 1.2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(TINYVS_SOURCES
    src/main.cpp
    src/icons.cpp
    src/renderer.cpp
    src/piecetree.cpp
    src/syntax.cpp
    src/workspace.cpp
    src/terminal.cpp
    src/agent.cpp
    src/cli_agent.cpp
    src/extensions.cpp
    src/workbench.cpp
)

if(WIN32)
    list(APPEND TINYVS_SOURCES src/platform_win32.cpp resources/tinyvs.rc)
    set_property(SOURCE resources/tinyvs.rc PROPERTY OBJECT_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/resources/tinyvs.ico;${CMAKE_CURRENT_SOURCE_DIR}/resources/tinyvs.manifest"
    )
    add_executable(tinyvs WIN32 ${TINYVS_SOURCES})
    target_include_directories(tinyvs PRIVATE resources)
    target_compile_definitions(tinyvs PRIVATE UNICODE _UNICODE)
    target_link_libraries(tinyvs PRIVATE gdi32 user32 comdlg32 shell32 ole32 uuid dwmapi)
else()
    list(APPEND TINYVS_SOURCES src/platform_linux.cpp)
    find_package(X11 REQUIRED)
    find_package(Threads REQUIRED)
    add_executable(tinyvs ${TINYVS_SOURCES})
    target_include_directories(tinyvs PRIVATE ${X11_INCLUDE_DIR})
    target_link_libraries(tinyvs PRIVATE ${X11_LIBRARIES} Threads::Threads dl util)
endif()
