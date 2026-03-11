add_library(server_domain STATIC
    src/domain/storage_error.cpp
)

target_include_directories(server_domain
    PUBLIC
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

target_compile_features(server_domain PUBLIC cxx_std_23)
