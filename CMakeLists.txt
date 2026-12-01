cmake_minimum_required(VERSION 3.21)

set(APP_VERSION "0.3.3" CACHE STRING "Application version (overridden by release tag)")
project(VersionDownloadTool VERSION ${APP_VERSION} LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

set(CMAKE_AUTOUIC ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Widgets Network)

qt_standard_project_setup()

qt_add_executable(VersionDownloadTool
    src/main.cpp
    src/mainwindow.cpp
    src/mainwindow.h
    src/core/RemoteFileItem.h
    src/core/RemoteScanner.h
    src/core/RemoteScanner.cpp
    src/core/DownloadTask.h
    src/core/DownloadTask.cpp
    src/core/DownloadManager.h
    src/core/DownloadManager.cpp
    src/ui/DownloadTableModel.h
    src/ui/DownloadTableModel.cpp
)

target_compile_definitions(VersionDownloadTool PRIVATE APP_VERSION="${PROJECT_VERSION}")
target_link_libraries(VersionDownloadTool PRIVATE Qt6::Core Qt6::Widgets Qt6::Network)

set_target_properties(VersionDownloadTool PROPERTIES
    WIN32_EXECUTABLE TRUE
)

include(CTest)
if(BUILD_TESTING)
    find_package(Qt6 REQUIRED COMPONENTS Test)
    add_executable(download_tests tests/download_tests.cpp src/core/DownloadTask.cpp src/core/DownloadManager.cpp src/core/RemoteScanner.cpp)
    target_link_libraries(download_tests PRIVATE Qt6::Core Qt6::Network Qt6::Test)
    target_include_directories(download_tests PRIVATE src)
    add_test(NAME download_tests COMMAND download_tests)
endif()
