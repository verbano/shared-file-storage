#include "shared_file_storage/server/storage/filesystem_storage_backend.hpp"

#include "shared_file_storage/server/domain/storage_error.hpp"

#include <algorithm>
#include <chrono>
#include <system_error>
#include <utility>

namespace shared_file_storage::server::storage {

namespace {

using domain::StorageError;
using domain::StorageErrorCode;

domain::FileTimestamp to_system_time(const std::filesystem::file_time_type file_time) {
    const auto file_now = std::filesystem::file_time_type::clock::now();
    const auto system_now = std::chrono::system_clock::now();
    return std::chrono::time_point_cast<domain::FileTimestamp::duration>(system_now + (file_time - file_now));
}

StorageError make_io_error(const std::string& message) {
    return StorageError(StorageErrorCode::io_failure, message);
}

StorageExpected<bool> exists_with_error(const std::filesystem::path& path, const std::string& error_message) {
    std::error_code error_code;
    const bool exists = std::filesystem::exists(path, error_code);
    if (error_code) {
        return std::unexpected(make_io_error(error_message));
    }

    return exists;
}

}  // namespace

FileReadHandle::FileReadHandle(std::filesystem::path file_path, FileMetadata metadata, std::ifstream stream)
    : file_path_(std::move(file_path)),
      metadata_(std::move(metadata)),
      stream_(std::move(stream)) {
}

const FileMetadata& FileReadHandle::metadata() const noexcept {
    return metadata_;
}

StorageExpected<std::vector<std::byte>> FileReadHandle::read_chunk(const FileOffset offset, const std::size_t max_bytes) {
    if (offset > metadata_.size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_offset, "Read offset exceeds file size."));
    }

    if (max_bytes == 0 || offset == metadata_.size_bytes) {
        return std::vector<std::byte>{};
    }

    const auto remaining_bytes = metadata_.size_bytes - offset;
    const auto chunk_size = static_cast<std::size_t>(std::min<std::uint64_t>(remaining_bytes, max_bytes));

    std::vector<std::byte> buffer(chunk_size);
    stream_.clear();
    stream_.seekg(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        return std::unexpected(make_io_error("Failed to seek for reading: " + file_path_.string()));
    }

    stream_.read(reinterpret_cast<char*>(buffer.data()), static_cast<std::streamsize>(chunk_size));
    const auto read_bytes = static_cast<std::size_t>(stream_.gcount());
    if (read_bytes != chunk_size && !stream_.eof()) {
        return std::unexpected(make_io_error("Failed to read chunk from file: " + file_path_.string()));
    }

    buffer.resize(read_bytes);
    return buffer;
}

FileWriteHandle::FileWriteHandle(
    std::filesystem::path staging_path,
    std::filesystem::path final_path,
    UploadRequest request,
    std::fstream stream,
    const FileSize committed_bytes
)
    : staging_path_(std::move(staging_path)),
      final_path_(std::move(final_path)),
      request_(std::move(request)),
      stream_(std::move(stream)),
      committed_bytes_(committed_bytes) {
}

UploadSession FileWriteHandle::session() const noexcept {
    return UploadSession{
        .file_name = request_.file_name,
        .total_size_bytes = request_.total_size_bytes,
        .committed_bytes = committed_bytes_,
    };
}

StorageExpected<void> FileWriteHandle::write_chunk(const FileOffset offset, const std::span<const std::byte> chunk) {
    if (offset != committed_bytes_) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_offset, "Upload offset does not match committed size."));
    }

    const auto chunk_size = static_cast<FileSize>(chunk.size());
    if (committed_bytes_ + chunk_size > request_.total_size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::chunk_out_of_range, "Chunk exceeds declared file size."));
    }

    if (chunk.empty()) {
        return {};
    }

    stream_.clear();
    stream_.seekp(static_cast<std::streamoff>(offset), std::ios::beg);
    if (!stream_) {
        return std::unexpected(make_io_error("Failed to seek for writing: " + staging_path_.string()));
    }

    stream_.write(reinterpret_cast<const char*>(chunk.data()), static_cast<std::streamsize>(chunk.size()));
    if (!stream_) {
        return std::unexpected(make_io_error("Failed to write chunk to file: " + staging_path_.string()));
    }

    stream_.flush();
    if (!stream_) {
        return std::unexpected(make_io_error("Failed to flush chunk to file: " + staging_path_.string()));
    }

    committed_bytes_ += chunk_size;
    return {};
}

StorageExpected<FileMetadata> FileWriteHandle::commit() {
    if (committed_) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Upload has already been committed."));
    }

    if (committed_bytes_ != request_.total_size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_ready, "Upload is incomplete and cannot be committed."));
    }

    if (const auto close_result = close(); !close_result) {
        return std::unexpected(close_result.error());
    }

    std::error_code error_code;
    const bool final_exists = std::filesystem::exists(final_path_, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to inspect target file before commit: " + final_path_.string()));
    }

    if (final_exists && request_.overwrite_mode == OverwriteMode::reject_existing) {
        return std::unexpected(StorageError(StorageErrorCode::file_already_exists, "Target file already exists."));
    }

    if (final_exists && request_.overwrite_mode == OverwriteMode::replace_existing) {
        std::filesystem::remove(final_path_, error_code);
        if (error_code) {
            return std::unexpected(make_io_error("Failed to remove existing file: " + final_path_.string()));
        }
    }

    std::filesystem::rename(staging_path_, final_path_, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to finalize upload: " + staging_path_.string()));
    }

    committed_ = true;

    const auto file_size = std::filesystem::file_size(final_path_, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to read finalized file size: " + final_path_.string()));
    }

    const auto last_write_time = std::filesystem::last_write_time(final_path_, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to read finalized file timestamp: " + final_path_.string()));
    }

    return FileMetadata{
        .name = request_.file_name,
        .size_bytes = file_size,
        .last_modified_at = to_system_time(last_write_time),
    };
}

StorageExpected<void> FileWriteHandle::close() {
    if (stream_.is_open()) {
        stream_.flush();
        if (!stream_) {
            return std::unexpected(make_io_error("Failed to flush upload stream: " + staging_path_.string()));
        }

        stream_.close();
        if (stream_.fail()) {
            return std::unexpected(make_io_error("Failed to close upload stream: " + staging_path_.string()));
        }
    }

    return {};
}

FilesystemStorageBackend::FilesystemStorageBackend(FilesystemStorageConfig config)
    : config_(std::move(config)) {
    if (config_.root_directory.empty()) {
        throw StorageError(StorageErrorCode::io_failure, "Storage root directory must not be empty.");
    }

    if (config_.staging_directory_name.empty()) {
        throw StorageError(StorageErrorCode::io_failure, "Staging directory name must not be empty.");
    }

    if (const auto ensure_result = ensure_directories_exist(); !ensure_result) {
        throw ensure_result.error();
    }
}

StorageExpected<std::vector<FileMetadata>> FilesystemStorageBackend::list_files() const {
    std::lock_guard lock(mutex_);

    if (const auto ensure_result = ensure_directories_exist(); !ensure_result) {
        return std::unexpected(ensure_result.error());
    }

    std::vector<FileMetadata> files;
    std::error_code error_code;
    for (const auto& entry : std::filesystem::directory_iterator(config_.root_directory, error_code)) {
        if (error_code) {
            return std::unexpected(make_io_error("Failed to enumerate storage directory."));
        }

        if (!entry.is_regular_file()) {
            continue;
        }

        auto metadata = read_metadata(entry.path());
        if (!metadata) {
            return std::unexpected(metadata.error());
        }

        files.push_back(std::move(metadata.value()));
    }

    std::ranges::sort(files, [](const FileMetadata& left, const FileMetadata& right) {
        return left.name.value() < right.name.value();
    });

    return files;
}

StorageExpected<FileMetadata> FilesystemStorageBackend::get_metadata(const FileName& file_name) const {
    std::lock_guard lock(mutex_);
    return read_metadata(final_path_for(file_name));
}

StorageExpected<bool> FilesystemStorageBackend::file_exists(const FileName& file_name) const {
    std::lock_guard lock(mutex_);
    return exists_with_error(final_path_for(file_name), "Failed to check file existence.");
}

StorageExpected<bool> FilesystemStorageBackend::upload_exists(const FileName& file_name) const {
    std::lock_guard lock(mutex_);
    return exists_with_error(staging_path_for(file_name), "Failed to check upload existence.");
}

StorageExpected<FileSize> FilesystemStorageBackend::total_size_bytes() const {
    std::lock_guard lock(mutex_);

    if (const auto ensure_result = ensure_directories_exist(); !ensure_result) {
        return std::unexpected(ensure_result.error());
    }

    FileSize total_size = 0;
    std::error_code error_code;
    for (const auto& entry : std::filesystem::directory_iterator(config_.root_directory, error_code)) {
        if (error_code) {
            return std::unexpected(make_io_error("Failed to enumerate storage directory."));
        }

        if (!entry.is_regular_file()) {
            continue;
        }

        total_size += entry.file_size(error_code);
        if (error_code) {
            return std::unexpected(make_io_error("Failed to read file size."));
        }
    }

    return total_size;
}

StorageExpected<FileReadHandle> FilesystemStorageBackend::open_read(const FileName& file_name) const {
    std::lock_guard lock(mutex_);

    auto metadata = read_metadata(final_path_for(file_name));
    if (!metadata) {
        return std::unexpected(metadata.error());
    }

    std::ifstream stream(final_path_for(file_name), std::ios::binary);
    if (!stream.is_open()) {
        return std::unexpected(make_io_error("Failed to open file for reading."));
    }

    return FileReadHandle(final_path_for(file_name), std::move(metadata.value()), std::move(stream));
}

StorageExpected<FileWriteHandle> FilesystemStorageBackend::create_upload(const UploadRequest& request) {
    std::lock_guard lock(mutex_);

    if (request.total_size_bytes == 0) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_file_size, "Declared upload size must be positive."));
    }

    if (const auto ensure_result = ensure_directories_exist(); !ensure_result) {
        return std::unexpected(ensure_result.error());
    }

    auto final_exists = exists_with_error(
        final_path_for(request.file_name),
        "Failed to inspect target file before upload creation."
    );
    if (!final_exists) {
        return std::unexpected(final_exists.error());
    }

    if (final_exists.value() && request.overwrite_mode == OverwriteMode::reject_existing) {
        return std::unexpected(StorageError(StorageErrorCode::file_already_exists, "Target file already exists."));
    }

    const auto staging_path = staging_path_for(request.file_name);
    auto staging_exists = exists_with_error(staging_path, "Failed to inspect staging file before upload creation.");
    if (!staging_exists) {
        return std::unexpected(staging_exists.error());
    }

    if (staging_exists.value()) {
        return std::unexpected(StorageError(StorageErrorCode::upload_in_progress, "Upload staging file already exists."));
    }

    std::fstream stream(staging_path, std::ios::binary | std::ios::in | std::ios::out | std::ios::trunc);
    if (!stream.is_open()) {
        std::ofstream create_stream(staging_path, std::ios::binary | std::ios::trunc);
        create_stream.close();
        stream.open(staging_path, std::ios::binary | std::ios::in | std::ios::out);
    }

    if (!stream.is_open()) {
        return std::unexpected(make_io_error("Failed to create staging file."));
    }

    return FileWriteHandle(staging_path, final_path_for(request.file_name), request, std::move(stream), 0);
}

StorageExpected<FileWriteHandle> FilesystemStorageBackend::resume_upload(const UploadRequest& request) {
    std::lock_guard lock(mutex_);

    if (request.total_size_bytes == 0) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_file_size, "Declared upload size must be positive."));
    }

    const auto staging_path = staging_path_for(request.file_name);
    auto staging_exists = exists_with_error(staging_path, "Failed to inspect staging file for resume.");
    if (!staging_exists) {
        return std::unexpected(staging_exists.error());
    }

    if (!staging_exists.value()) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "Upload staging file does not exist."));
    }

    std::error_code error_code;
    const auto current_size = std::filesystem::file_size(staging_path, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to read staging file size."));
    }

    if (current_size > request.total_size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_file_size, "Staging file is larger than declared upload size."));
    }

    std::fstream stream(staging_path, std::ios::binary | std::ios::in | std::ios::out);
    if (!stream.is_open()) {
        return std::unexpected(make_io_error("Failed to open staging file for resume."));
    }

    return FileWriteHandle(staging_path, final_path_for(request.file_name), request, std::move(stream), current_size);
}

StorageExpected<void> FilesystemStorageBackend::discard_upload(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    std::error_code error_code;
    const auto removed = std::filesystem::remove(staging_path_for(file_name), error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to remove staging file."));
    }

    if (!removed) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "Upload staging file does not exist."));
    }

    return {};
}

StorageExpected<void> FilesystemStorageBackend::remove_file(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    std::error_code error_code;
    const auto removed = std::filesystem::remove(final_path_for(file_name), error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to remove file from storage."));
    }

    if (!removed) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File does not exist."));
    }

    return {};
}

std::filesystem::path FilesystemStorageBackend::final_path_for(const FileName& file_name) const {
    return config_.root_directory / file_name.value();
}

std::filesystem::path FilesystemStorageBackend::staging_path_for(const FileName& file_name) const {
    return config_.root_directory / config_.staging_directory_name / (file_name.value() + ".part");
}

StorageExpected<FileMetadata> FilesystemStorageBackend::read_metadata(const std::filesystem::path& file_path) const {
    auto exists = exists_with_error(file_path, "Failed to inspect file metadata: " + file_path.string());
    if (!exists) {
        return std::unexpected(exists.error());
    }

    if (!exists.value()) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File does not exist."));
    }

    std::error_code error_code;
    const auto file_size = std::filesystem::file_size(file_path, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to read file size: " + file_path.string()));
    }

    const auto last_write_time = std::filesystem::last_write_time(file_path, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to read file timestamp: " + file_path.string()));
    }

    return FileMetadata{
        .name = FileName(file_path.filename().string()),
        .size_bytes = file_size,
        .last_modified_at = to_system_time(last_write_time),
    };
}

StorageExpected<void> FilesystemStorageBackend::ensure_directories_exist() const {
    std::error_code error_code;
    std::filesystem::create_directories(config_.root_directory, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to create storage root directory."));
    }

    std::filesystem::create_directories(config_.root_directory / config_.staging_directory_name, error_code);
    if (error_code) {
        return std::unexpected(make_io_error("Failed to create staging directory."));
    }

    return {};
}

}  // namespace shared_file_storage::server::storage
