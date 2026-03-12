#pragma once

#include "shared_file_storage/server/domain/domain.hpp"
#include "shared_file_storage/server/storage/storage_backend.hpp"
#include "shared_file_storage/server/sync/file_state_manager.hpp"

#include <cstddef>
#include <span>
#include <vector>

namespace shared_file_storage::server::service {

using domain::DownloadSession;
using domain::FileMetadata;
using domain::FileName;
using domain::FileOffset;
using domain::FileSize;
using domain::StorageExpected;
using domain::StorageQuota;
using domain::UploadRequest;
using domain::UploadSession;

struct FileStorageServiceConfig {
    StorageQuota quota;
};

class FileStorageService {
public:
    class DownloadOperation;
    class UploadOperation;

    FileStorageService(
        storage::IStorageBackend& backend,
        sync::FileStateManager& state_manager,
        FileStorageServiceConfig config
    );

    [[nodiscard]] StorageExpected<std::vector<FileMetadata>> list_files() const;
    [[nodiscard]] StorageExpected<bool> file_exists(const FileName& file_name) const;
    [[nodiscard]] StorageExpected<FileMetadata> get_file_metadata(const FileName& file_name) const;

    [[nodiscard]] StorageExpected<DownloadOperation> open_download(const FileName& file_name, FileOffset offset = 0);
    [[nodiscard]] StorageExpected<UploadOperation> begin_upload(const UploadRequest& request);
    [[nodiscard]] StorageExpected<UploadOperation> resume_upload(const UploadRequest& request);
    [[nodiscard]] StorageExpected<void> delete_file(const FileName& file_name);

private:
    enum class UploadStartMode {
        create_new,
        resume_existing,
    };

    [[nodiscard]] StorageExpected<UploadOperation> start_upload(
        const UploadRequest& request,
        UploadStartMode mode
    );
    [[nodiscard]] StorageExpected<void> validate_quota_for_upload(const UploadRequest& request) const;
    [[nodiscard]] StorageExpected<void> bootstrap_known_files();

    storage::IStorageBackend& backend_;
    sync::FileStateManager& state_manager_;
    FileStorageServiceConfig config_;
};

class FileStorageService::DownloadOperation {
public:
    DownloadOperation(
        storage::FileReadHandle handle,
        sync::FileStateManager::ReadLease lease,
        FileOffset next_offset
    );

    DownloadOperation(DownloadOperation&&) noexcept = default;
    DownloadOperation& operator=(DownloadOperation&&) noexcept = delete;

    DownloadOperation(const DownloadOperation&) = delete;
    DownloadOperation& operator=(const DownloadOperation&) = delete;

    ~DownloadOperation() = default;

    [[nodiscard]] const FileMetadata& metadata() const noexcept;
    [[nodiscard]] DownloadSession session() const noexcept;
    [[nodiscard]] StorageExpected<std::vector<std::byte>> read_next(std::size_t max_bytes);

private:
    storage::FileReadHandle handle_;
    sync::FileStateManager::ReadLease lease_;
    FileOffset next_offset_;
};

class FileStorageService::UploadOperation {
public:
    UploadOperation(
        storage::IStorageBackend& backend,
        storage::FileWriteHandle handle,
        sync::FileStateManager::WriteLease lease
    );

    UploadOperation(UploadOperation&&) noexcept = default;
    UploadOperation& operator=(UploadOperation&&) noexcept = delete;

    UploadOperation(const UploadOperation&) = delete;
    UploadOperation& operator=(const UploadOperation&) = delete;

    ~UploadOperation() = default;

    [[nodiscard]] UploadSession session() const noexcept;
    [[nodiscard]] StorageExpected<void> write_chunk(std::span<const std::byte> chunk);
    [[nodiscard]] StorageExpected<FileMetadata> commit();
    [[nodiscard]] StorageExpected<void> cancel();

private:
    storage::IStorageBackend* backend_;
    storage::FileWriteHandle handle_;
    sync::FileStateManager::WriteLease lease_;
    bool finished_{false};
};

}  // namespace shared_file_storage::server::service
