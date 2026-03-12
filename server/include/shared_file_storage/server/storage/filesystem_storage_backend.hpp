#pragma once

#include "shared_file_storage/server/storage/storage_backend.hpp"

#include <mutex>

namespace shared_file_storage::server::storage {

class FilesystemStorageBackend final : public IStorageBackend {
public:
    explicit FilesystemStorageBackend(FilesystemStorageConfig config);

    [[nodiscard]] StorageExpected<std::vector<FileMetadata>> list_files() const override;
    [[nodiscard]] StorageExpected<FileMetadata> get_metadata(const FileName& file_name) const override;
    [[nodiscard]] StorageExpected<bool> file_exists(const FileName& file_name) const override;
    [[nodiscard]] StorageExpected<bool> upload_exists(const FileName& file_name) const override;
    [[nodiscard]] StorageExpected<FileSize> total_size_bytes() const override;
    [[nodiscard]] StorageExpected<FileReadHandle> open_read(const FileName& file_name) const override;
    [[nodiscard]] StorageExpected<FileWriteHandle> create_upload(const UploadRequest& request) override;
    [[nodiscard]] StorageExpected<FileWriteHandle> resume_upload(const UploadRequest& request) override;
    [[nodiscard]] StorageExpected<void> discard_upload(const FileName& file_name) override;
    [[nodiscard]] StorageExpected<void> remove_file(const FileName& file_name) override;

private:
    [[nodiscard]] std::filesystem::path final_path_for(const FileName& file_name) const;
    [[nodiscard]] std::filesystem::path staging_path_for(const FileName& file_name) const;
    [[nodiscard]] StorageExpected<FileMetadata> read_metadata(const std::filesystem::path& file_path) const;
    [[nodiscard]] StorageExpected<void> ensure_directories_exist() const;

    FilesystemStorageConfig config_;
    mutable std::mutex mutex_;
};

}  // namespace shared_file_storage::server::storage
