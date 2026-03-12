#pragma once

#include "shared_file_storage/server/domain/domain.hpp"

#include <cstddef>
#include <filesystem>
#include <fstream>
#include <span>
#include <vector>

namespace shared_file_storage::server::storage {

using domain::DownloadSession;
using domain::FileMetadata;
using domain::FileName;
using domain::FileOffset;
using domain::FileSize;
using domain::OverwriteMode;
using domain::StorageExpected;
using domain::UploadRequest;
using domain::UploadSession;

struct FilesystemStorageConfig {
    std::filesystem::path root_directory;
    std::string staging_directory_name{".staging"};
};

class FileReadHandle {
public:
    FileReadHandle(std::filesystem::path file_path, FileMetadata metadata, std::ifstream stream);

    FileReadHandle(FileReadHandle&&) noexcept = default;
    FileReadHandle& operator=(FileReadHandle&&) noexcept = default;

    FileReadHandle(const FileReadHandle&) = delete;
    FileReadHandle& operator=(const FileReadHandle&) = delete;

    ~FileReadHandle() = default;

    [[nodiscard]] const FileMetadata& metadata() const noexcept;
    [[nodiscard]] StorageExpected<std::vector<std::byte>> read_chunk(FileOffset offset, std::size_t max_bytes);

private:
    std::filesystem::path file_path_;
    FileMetadata metadata_;
    std::ifstream stream_;
};

class FileWriteHandle {
public:
    FileWriteHandle(
        std::filesystem::path staging_path,
        std::filesystem::path final_path,
        UploadRequest request,
        std::fstream stream,
        FileSize committed_bytes
    );

    FileWriteHandle(FileWriteHandle&&) noexcept = default;
    FileWriteHandle& operator=(FileWriteHandle&&) noexcept = default;

    FileWriteHandle(const FileWriteHandle&) = delete;
    FileWriteHandle& operator=(const FileWriteHandle&) = delete;

    ~FileWriteHandle() = default;

    [[nodiscard]] UploadSession session() const noexcept;
    [[nodiscard]] StorageExpected<void> write_chunk(FileOffset offset, std::span<const std::byte> chunk);
    [[nodiscard]] StorageExpected<FileMetadata> commit();
    [[nodiscard]] StorageExpected<void> close();

private:
    std::filesystem::path staging_path_;
    std::filesystem::path final_path_;
    UploadRequest request_;
    std::fstream stream_;
    FileSize committed_bytes_;
    bool committed_{false};
};

class IStorageBackend {
public:
    virtual ~IStorageBackend() = default;

    [[nodiscard]] virtual StorageExpected<std::vector<FileMetadata>> list_files() const = 0;
    [[nodiscard]] virtual StorageExpected<FileMetadata> get_metadata(const FileName& file_name) const = 0;
    [[nodiscard]] virtual StorageExpected<bool> file_exists(const FileName& file_name) const = 0;
    [[nodiscard]] virtual StorageExpected<bool> upload_exists(const FileName& file_name) const = 0;
    [[nodiscard]] virtual StorageExpected<FileSize> total_size_bytes() const = 0;
    [[nodiscard]] virtual StorageExpected<FileReadHandle> open_read(const FileName& file_name) const = 0;
    [[nodiscard]] virtual StorageExpected<FileWriteHandle> create_upload(const UploadRequest& request) = 0;
    [[nodiscard]] virtual StorageExpected<FileWriteHandle> resume_upload(const UploadRequest& request) = 0;
    [[nodiscard]] virtual StorageExpected<void> discard_upload(const FileName& file_name) = 0;
    [[nodiscard]] virtual StorageExpected<void> remove_file(const FileName& file_name) = 0;
};

}  // namespace shared_file_storage::server::storage
