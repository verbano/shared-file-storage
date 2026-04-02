#include "shared_file_storage/server/domain/storage_error.hpp"
#include "shared_file_storage/server/net/tcp_api_server.hpp"
#include "shared_file_storage/server/service/file_storage_service.hpp"
#include "shared_file_storage/server/storage/filesystem_storage_backend.hpp"
#include "shared_file_storage/server/sync/file_state_manager.hpp"

#include <cstdint>
#include <exception>
#include <filesystem>
#include <iostream>
#include <string>

namespace {

constexpr std::uint64_t kDefaultQuotaBytes = 1024ULL * 1024ULL * 1024ULL;

}  // namespace

int main(int argc, char* argv[]) {
    const std::filesystem::path root_directory = argc > 1 ? argv[1] : std::filesystem::path("storage");
    const std::uint16_t port = argc > 2 ? static_cast<std::uint16_t>(std::stoi(argv[2])) : 9090;
    const std::uint64_t quota_bytes = argc > 3 ? static_cast<std::uint64_t>(std::stoull(argv[3])) : kDefaultQuotaBytes;

    try {
        shared_file_storage::server::storage::FilesystemStorageBackend backend(
            shared_file_storage::server::storage::FilesystemStorageConfig{
                .root_directory = root_directory,
            }
        );
        shared_file_storage::server::sync::FileStateManager state_manager;
        shared_file_storage::server::service::FileStorageService storage_service(
            backend,
            state_manager,
            shared_file_storage::server::service::FileStorageServiceConfig{
                .quota = shared_file_storage::server::domain::StorageQuota{
                    .max_size_bytes = quota_bytes,
                },
            }
        );

        shared_file_storage::server::net::TcpApiServer server(
            storage_service,
            shared_file_storage::server::net::TcpApiServer::Config{
                .bind_address = "0.0.0.0",
                .port = port,
            }
        );

        std::cout << "Server is listening on 0.0.0.0:" << port << '\n';
        std::cout << "Storage root: " << root_directory << '\n';
        std::cout << "Quota bytes: " << quota_bytes << '\n';

        const auto run_result = server.run();
        if (!run_result) {
            std::cerr << "Server failed: " << run_result.error().what() << '\n';
            return 1;
        }

        return 0;
    } catch (const shared_file_storage::server::domain::StorageError& error) {
        std::cerr << "Storage error [" << shared_file_storage::server::domain::to_string(error.code()) << "]: " << error.what()
                  << '\n';
        return 1;
    } catch (const std::exception& error) {
        std::cerr << "Unhandled error: " << error.what() << '\n';
        return 1;
    }
}
