cmake_minimum_required(VERSION 3.20)

project(shared_file_storage)

set(CMAKE_CXX_STANDARD 23)

include(CTest)

if(BUILD_TESTING)
    include(FetchContent)

    set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

    FetchContent_Declare(
        googletest
        URL https://github.com/google/googletest/archive/refs/tags/v1.14.0.zip
        DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    )

    FetchContent_MakeAvailable(googletest)
endif()

add_subdirectory(server)

find_package(Qt6 QUIET COMPONENTS Core Widgets Network Test)
if(Qt6_FOUND)
    add_subdirectory(client)
else()
    find_package(Qt5 QUIET COMPONENTS Core Widgets Network Test)
    if(Qt5_FOUND)
        add_subdirectory(client)
    endif()
endif()
