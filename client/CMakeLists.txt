set(CMAKE_AUTOMOC ON)

if(Qt6_FOUND)
    set(QT_VERSION_MAJOR 6)
    set(QT_LIB_PREFIX Qt6)
else()
    set(QT_VERSION_MAJOR 5)
    set(QT_LIB_PREFIX Qt5)
endif()

add_library(client_core STATIC
    include/shared_file_storage/client/network_worker.hpp
    include/shared_file_storage/client/protocol_client.hpp
    include/shared_file_storage/client/remote_file.hpp
    src/protocol_client.cpp
    src/network_worker.cpp
)

target_include_directories(client_core
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(client_core
    PUBLIC
        ${QT_LIB_PREFIX}::Core
        ${QT_LIB_PREFIX}::Network
)

target_compile_features(client_core PUBLIC cxx_std_20)

add_executable(client_app
    include/shared_file_storage/client/main_window.hpp
    src/main.cpp
    src/main_window.cpp
)

target_include_directories(client_app
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(client_app
    PRIVATE
        client_core
        ${QT_LIB_PREFIX}::Widgets
)

target_compile_features(client_app PRIVATE cxx_std_20)

if(BUILD_TESTING)
    add_executable(client_tests
        tests/client_protocol_tests.cpp
    )

    target_link_libraries(client_tests
        PRIVATE
            client_core
            ${QT_LIB_PREFIX}::Test
    )

    target_compile_features(client_tests PRIVATE cxx_std_20)

    add_test(NAME client_tests COMMAND client_tests)
endif()
