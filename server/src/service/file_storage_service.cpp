#include "shared_file_storage/server/service/file_storage_service.hpp"

#include "shared_file_storage/server/domain/storage_error.hpp"

#include <algorithm>
#include <utility>

namespace shared_file_storage::server::service {

namespace {

using domain::StorageError;
using domain::StorageErrorCode;

}  // namespace

FileStorageService::FileStorageService(
    storage::IStorageBackend& backend,
    sync::FileStateManager& state_manager,
    FileStorageServiceConfig config
)
    : backend_(backend),
      state_manager_(state_manager),
      config_(std::move(config)) {
    if (!config_.quota.is_valid()) {
        throw StorageError(StorageErrorCode::invalid_quota, "Storage quota must be positive.");
    }

    if (const auto bootstrap_result = bootstrap_known_files(); !bootstrap_result) {
        throw bootstrap_result.error();
    }
}

StorageExpected<std::vector<FileMetadata>> FileStorageService::list_files() const {
    auto files = backend_.list_files();
    if (!files) {
        return std::unexpected(files.error());
    }

    std::vector<FileMetadata> visible_files;
    visible_files.reserve(files->size());
    for (auto& metadata : files.value()) {
        if (state_manager_.is_visible(metadata.name)) {
            visible_files.push_back(std::move(metadata));
        }
    }

    std::ranges::sort(visible_files, [](const FileMetadata& left, const FileMetadata& right) {
        return left.name.value() < right.name.value();
    });

    return visible_files;
}

StorageExpected<bool> FileStorageService::file_exists(const FileName& file_name) const {
    auto exists = backend_.file_exists(file_name);
    if (!exists) {
        return std::unexpected(exists.error());
    }

    return exists.value() && state_manager_.is_visible(file_name);
}

StorageExpected<FileMetadata> FileStorageService::get_file_metadata(const FileName& file_name) const {
    if (!state_manager_.is_visible(file_name)) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File is not available."));
    }

    return backend_.get_metadata(file_name);
}

StorageExpected<FileStorageService::DownloadOperation> FileStorageService::open_download(const FileName& file_name, const FileOffset offset) {
    auto lease = state_manager_.try_acquire_read(file_name);
    if (!lease) {
        return std::unexpected(lease.error());
    }

    auto handle = backend_.open_read(file_name);
    if (!handle) {
        return std::unexpected(handle.error());
    }

    if (offset > handle->metadata().size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_offset, "Download offset exceeds file size."));
    }

    return DownloadOperation(std::move(handle.value()), std::move(lease.value()), offset);
}

StorageExpected<FileStorageService::UploadOperation> FileStorageService::begin_upload(const UploadRequest& request) {
    if (auto quota_result = validate_quota_for_upload(request); !quota_result) {
        return std::unexpected(quota_result.error());
    }

    auto lease = state_manager_.try_acquire_write(request.file_name);
    if (!lease) {
        return std::unexpected(lease.error());
    }

    auto handle = backend_.create_upload(request);
    if (!handle) {
        return std::unexpected(handle.error());
    }

    return UploadOperation(backend_, std::move(handle.value()), std::move(lease.value()));
}

StorageExpected<FileStorageService::UploadOperation> FileStorageService::resume_upload(const UploadRequest& request) {
    if (auto quota_result = validate_quota_for_upload(request); !quota_result) {
        return std::unexpected(quota_result.error());
    }

    auto lease = state_manager_.try_acquire_write(request.file_name);
    if (!lease) {
        return std::unexpected(lease.error());
    }

    auto handle = backend_.resume_upload(request);
    if (!handle) {
        return std::unexpected(handle.error());
    }

    return UploadOperation(backend_, std::move(handle.value()), std::move(lease.value()));
}

StorageExpected<void> FileStorageService::delete_file(const FileName& file_name) {
    auto lease = state_manager_.try_acquire_delete(file_name);
    if (!lease) {
        return std::unexpected(lease.error());
    }

    auto remove_result = backend_.remove_file(file_name);
    if (!remove_result) {
        return std::unexpected(remove_result.error());
    }

    return lease->commit();
}

StorageExpected<void> FileStorageService::validate_quota_for_upload(const UploadRequest& request) const {
    if (request.total_size_bytes == 0) {
        return std::unexpected(StorageError(StorageErrorCode::invalid_file_size, "Declared upload size must be positive."));
    }

    auto total_size = backend_.total_size_bytes();
    if (!total_size) {
        return std::unexpected(total_size.error());
    }

    FileSize projected_size = total_size.value();
    auto existing_metadata = backend_.get_metadata(request.file_name);
    if (existing_metadata) {
        if (request.overwrite_mode == domain::OverwriteMode::replace_existing) {
            projected_size -= existing_metadata->size_bytes;
        }
    } else if (existing_metadata.error().code() != StorageErrorCode::file_not_found) {
        return std::unexpected(existing_metadata.error());
    }

    projected_size += request.total_size_bytes;
    if (projected_size > config_.quota.max_size_bytes) {
        return std::unexpected(StorageError(StorageErrorCode::quota_exceeded, "Storage quota would be exceeded by this upload."));
    }

    return {};
}

StorageExpected<void> FileStorageService::bootstrap_known_files() {
    auto files = backend_.list_files();
    if (!files) {
        return std::unexpected(files.error());
    }

    std::vector<FileName> names;
    names.reserve(files->size());
    for (const auto& file : files.value()) {
        names.push_back(file.name);
    }

    return state_manager_.register_available_files(names);
}

FileStorageService::DownloadOperation::DownloadOperation(
    storage::FileReadHandle handle,
    sync::FileStateManager::ReadLease lease,
    const FileOffset next_offset
)
    : handle_(std::move(handle)),
      lease_(std::move(lease)),
      next_offset_(next_offset) {
}

const FileMetadata& FileStorageService::DownloadOperation::metadata() const noexcept {
    return handle_.metadata();
}

DownloadSession FileStorageService::DownloadOperation::session() const noexcept {
    return DownloadSession{
        .file_name = handle_.metadata().name,
        .total_size_bytes = handle_.metadata().size_bytes,
        .next_offset = next_offset_,
    };
}

StorageExpected<std::vector<std::byte>> FileStorageService::DownloadOperation::read_next(const std::size_t max_bytes) {
    auto chunk = handle_.read_chunk(next_offset_, max_bytes);
    if (!chunk) {
        return std::unexpected(chunk.error());
    }

    next_offset_ += static_cast<FileOffset>(chunk->size());
    return chunk;
}

FileStorageService::UploadOperation::UploadOperation(
    storage::IStorageBackend& backend,
    storage::FileWriteHandle handle,
    sync::FileStateManager::WriteLease lease
)
    : backend_(&backend),
      handle_(std::move(handle)),
      lease_(std::move(lease)) {
}

UploadSession FileStorageService::UploadOperation::session() const noexcept {
    return handle_.session();
}

StorageExpected<void> FileStorageService::UploadOperation::write_chunk(const std::span<const std::byte> chunk) {
    const auto current_session = handle_.session();
    return handle_.write_chunk(current_session.committed_bytes, chunk);
}

StorageExpected<FileMetadata> FileStorageService::UploadOperation::commit() {
    if (finished_) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Upload operation has already finished."));
    }

    auto metadata = handle_.commit();
    if (!metadata) {
        return std::unexpected(metadata.error());
    }

    auto lease_result = lease_.commit();
    if (!lease_result) {
        return std::unexpected(lease_result.error());
    }

    finished_ = true;
    return metadata;
}

StorageExpected<void> FileStorageService::UploadOperation::cancel() {
    if (finished_) {
        return {};
    }

    if (auto close_result = handle_.close(); !close_result) {
        return std::unexpected(close_result.error());
    }

    const auto file_name = handle_.session().file_name;
    auto discard_result = backend_->discard_upload(file_name);
    if (!discard_result) {
        return std::unexpected(discard_result.error());
    }

    auto lease_result = lease_.cancel();
    if (!lease_result) {
        return std::unexpected(lease_result.error());
    }

    finished_ = true;
    return {};
}

}  // namespace shared_file_storage::server::service
