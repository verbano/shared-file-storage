#pragma once

#include "shared_file_storage/server/domain/domain.hpp"
#include "shared_file_storage/server/service/file_storage_service.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <thread>
#include <vector>

namespace shared_file_storage::server::service {

struct CleanupResult {
    std::vector<FileName> deleted_files;
    std::vector<FileName> skipped_busy_files;
    std::vector<FileName> failed_files;
};

class RetentionCleanupService {
public:
    RetentionCleanupService(
        FileStorageService& storage_service,
        domain::RetentionPolicy retention_policy,
        std::chrono::milliseconds scan_interval
    );

    RetentionCleanupService(const RetentionCleanupService&) = delete;
    RetentionCleanupService& operator=(const RetentionCleanupService&) = delete;

    ~RetentionCleanupService();

    [[nodiscard]] StorageExpected<CleanupResult> run_cleanup_now();
    [[nodiscard]] StorageExpected<CleanupResult> run_cleanup_now(domain::FileTimestamp now);

    [[nodiscard]] StorageExpected<void> start();
    [[nodiscard]] StorageExpected<void> stop();

    [[nodiscard]] bool is_running() const noexcept;

private:
    void worker_loop(std::stop_token stop_token);
    [[nodiscard]] bool is_expired(const FileMetadata& metadata, domain::FileTimestamp now) const noexcept;

    FileStorageService* storage_service_;
    domain::RetentionPolicy retention_policy_;
    std::chrono::milliseconds scan_interval_;
    mutable std::mutex mutex_;
    std::condition_variable_any wakeup_;
    std::jthread worker_;
    std::atomic<bool> running_{false};
};

}  // namespace shared_file_storage::server::service
