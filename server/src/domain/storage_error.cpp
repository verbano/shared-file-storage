#include "shared_file_storage/server/domain/storage_error.hpp"

namespace shared_file_storage::server::domain {

std::string_view to_string(const StorageErrorCode code) noexcept {
    switch (code) {
        case StorageErrorCode::invalid_file_name:
            return "invalid_file_name";
        case StorageErrorCode::invalid_file_size:
            return "invalid_file_size";
        case StorageErrorCode::invalid_offset:
            return "invalid_offset";
        case StorageErrorCode::invalid_quota:
            return "invalid_quota";
        case StorageErrorCode::invalid_retention_policy:
            return "invalid_retention_policy";
        case StorageErrorCode::file_not_found:
            return "file_not_found";
        case StorageErrorCode::file_already_exists:
            return "file_already_exists";
        case StorageErrorCode::overwrite_confirmation_required:
            return "overwrite_confirmation_required";
        case StorageErrorCode::overwrite_conflict:
            return "overwrite_conflict";
        case StorageErrorCode::file_busy:
            return "file_busy";
        case StorageErrorCode::upload_in_progress:
            return "upload_in_progress";
        case StorageErrorCode::file_not_ready:
            return "file_not_ready";
        case StorageErrorCode::quota_exceeded:
            return "quota_exceeded";
        case StorageErrorCode::chunk_out_of_range:
            return "chunk_out_of_range";
        case StorageErrorCode::io_failure:
            return "io_failure";
        case StorageErrorCode::operation_cancelled:
            return "operation_cancelled";
        case StorageErrorCode::internal_error:
            return "internal_error";
    }

    return "unknown_storage_error";
}

StorageError::StorageError(const StorageErrorCode code)
    : StorageError(code, std::string(to_string(code))) {
}

StorageError::StorageError(const StorageErrorCode code, std::string message)
    : std::runtime_error(std::move(message)),
      code_(code) {
}

StorageErrorCode StorageError::code() const noexcept {
    return code_;
}

}  // namespace shared_file_storage::server::domain
