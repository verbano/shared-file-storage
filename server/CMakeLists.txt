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

if(BUILD_TESTING)
    include(GoogleTest)

    add_executable(server_tests
        tests/server_tests.cpp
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
            GTest::gtest_main
    )

    target_compile_features(server_tests PRIVATE cxx_std_23)

    gtest_discover_tests(server_tests)
endif()
