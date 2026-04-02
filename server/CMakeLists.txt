add_library(server_domain STATIC
    src/domain/storage_error.cpp
)

target_include_directories(server_domain
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(server_domain PUBLIC cxx_std_23)

add_library(server_storage STATIC
    src/storage/filesystem_storage_backend.cpp
)

target_include_directories(server_storage
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(server_storage
    PUBLIC
        server_domain
)

target_compile_features(server_storage PUBLIC cxx_std_23)

add_library(server_sync STATIC
    src/sync/file_state_manager.cpp
)

target_include_directories(server_sync
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(server_sync
    PUBLIC
        server_domain
)

target_compile_features(server_sync PUBLIC cxx_std_23)

add_library(server_service STATIC
    src/service/file_storage_service.cpp
    src/service/retention_cleanup_service.cpp
)

target_include_directories(server_service
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(server_service
    PUBLIC
        server_domain
        server_storage
        server_sync
)

target_compile_features(server_service PUBLIC cxx_std_23)

include(FetchContent)

FetchContent_Declare(
    boost
    URL https://archives.boost.io/release/1.86.0/source/boost_1_86_0.tar.gz
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
)
FetchContent_MakeAvailable(boost)

add_library(server_net STATIC
    src/net/protocol.cpp
    src/net/tcp_api_server.cpp
)

target_include_directories(server_net
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
        ${boost_SOURCE_DIR}
)

target_link_libraries(server_net
    PUBLIC
        server_domain
        server_service
)

target_compile_features(server_net PUBLIC cxx_std_23)
target_compile_definitions(server_net
    PUBLIC
        BOOST_ERROR_CODE_HEADER_ONLY
)

if(WIN32)
    target_link_libraries(server_net PUBLIC ws2_32 mswsock)
endif()

add_executable(server_app
    src/net/server_main.cpp
)

target_include_directories(server_app
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_link_libraries(server_app
    PRIVATE
        server_domain
        server_storage
        server_sync
        server_service
        server_net
)

target_compile_features(server_app PRIVATE cxx_std_23)

if(BUILD_TESTING)
    include(GoogleTest)

    add_executable(server_tests
        tests/server_tests.cpp
        tests/net_protocol_tests.cpp
        tests/net_integration_tests.cpp
    )

    target_include_directories(server_tests
        PRIVATE
            ${CMAKE_CURRENT_SOURCE_DIR}/include
    )

    target_link_libraries(server_tests
        PRIVATE
            server_domain
            server_storage
            server_sync
            server_service
            server_net
            GTest::gtest_main
    )

    target_compile_features(server_tests PRIVATE cxx_std_23)

    gtest_discover_tests(server_tests)
endif()
