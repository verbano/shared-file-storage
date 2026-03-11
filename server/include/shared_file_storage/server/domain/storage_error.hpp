#pragma once

#include <expected>
#include <stdexcept>
#include <string>
#include <string_view>

namespace shared_file_storage::server::domain {

enum class StorageErrorCode {
    invalid_file_name,
    invalid_file_size,
    invalid_offset,
    invalid_quota,
    invalid_retention_policy,
    file_not_found,
    file_already_exists,
    overwrite_confirmation_required,
    overwrite_conflict,
    file_busy,
    upload_in_progress,
    file_not_ready,
    quota_exceeded,
    chunk_out_of_range,
    io_failure,
    operation_cancelled,
    internal_error,
};

[[nodiscard]] std::string_view to_string(StorageErrorCode code) noexcept;

class StorageError final : public std::runtime_error {
public:
    explicit StorageError(StorageErrorCode code);
    StorageError(StorageErrorCode code, std::string message);

    [[nodiscard]] StorageErrorCode code() const noexcept;

private:
    StorageErrorCode code_;
};

template <typename T>
using StorageExpected = std::expected<T, StorageError>;

}  // namespace shared_file_storage::server::domain
