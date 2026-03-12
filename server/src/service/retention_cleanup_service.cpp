#include "shared_file_storage/server/service/retention_cleanup_service.hpp"

#include "shared_file_storage/server/domain/storage_error.hpp"

#include <chrono>

namespace shared_file_storage::server::service {

namespace {

using domain::StorageError;
using domain::StorageErrorCode;

}  // namespace

RetentionCleanupService::RetentionCleanupService(
    FileStorageService& storage_service,
    domain::RetentionPolicy retention_policy,
    const std::chrono::milliseconds scan_interval
)
    : storage_service_(&storage_service),
      retention_policy_(retention_policy),
      scan_interval_(scan_interval) {
    if (!retention_policy_.enabled()) {
        throw StorageError(StorageErrorCode::invalid_retention_policy, "Retention policy must be enabled.");
    }

    if (scan_interval_ <= std::chrono::milliseconds::zero()) {
        throw StorageError(StorageErrorCode::invalid_retention_policy, "Cleanup scan interval must be positive.");
    }
}

RetentionCleanupService::~RetentionCleanupService() {
    static_cast<void>(stop());
}

StorageExpected<CleanupResult> RetentionCleanupService::run_cleanup_now() {
    return run_cleanup_now(std::chrono::system_clock::now());
}

StorageExpected<CleanupResult> RetentionCleanupService::run_cleanup_now(const domain::FileTimestamp now) {
    auto files = storage_service_->list_files();
    if (!files) {
        return std::unexpected(files.error());
    }

    CleanupResult result;
    for (const auto& metadata : files.value()) {
        if (!is_expired(metadata, now)) {
            continue;
        }

        auto delete_result = storage_service_->delete_file(metadata.name);
        if (delete_result) {
            result.deleted_files.push_back(metadata.name);
            continue;
        }

        const auto error_code = delete_result.error().code();
        if (error_code == StorageErrorCode::file_busy) {
            result.skipped_busy_files.push_back(metadata.name);
            continue;
        }

        result.failed_files.push_back(metadata.name);
    }

    return result;
}

StorageExpected<void> RetentionCleanupService::start() {
    std::lock_guard lock(mutex_);

    if (running_.load()) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Cleanup worker is already running."));
    }

    worker_ = std::jthread([this](std::stop_token stop_token) {
        worker_loop(stop_token);
    });
    running_.store(true);
    return {};
}

StorageExpected<void> RetentionCleanupService::stop() {
    std::jthread worker_to_stop;
    {
        std::lock_guard lock(mutex_);
        if (!running_.load()) {
            return {};
        }

        worker_.request_stop();
        wakeup_.notify_all();
        worker_to_stop = std::move(worker_);
        running_.store(false);
    }

    if (worker_to_stop.joinable()) {
        worker_to_stop.join();
    }

    return {};
}

bool RetentionCleanupService::is_running() const noexcept {
    return running_.load();
}

void RetentionCleanupService::worker_loop(const std::stop_token stop_token) {
    std::mutex wait_mutex;
    std::unique_lock wait_lock(wait_mutex);

    while (!stop_token.stop_requested()) {
        static_cast<void>(run_cleanup_now());
        wakeup_.wait_for(wait_lock, stop_token, scan_interval_, [] {
            return false;
        });
    }
}

bool RetentionCleanupService::is_expired(const FileMetadata& metadata, const domain::FileTimestamp now) const noexcept {
    return metadata.last_modified_at + retention_policy_.max_file_age <= now;
}

}  // namespace shared_file_storage::server::service
