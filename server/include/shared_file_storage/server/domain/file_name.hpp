#pragma once

#include "shared_file_storage/server/domain/storage_error.hpp"

#include <string>
#include <string_view>

namespace shared_file_storage::server::domain {

class FileName {
public:
    explicit FileName(std::string value)
        : value_(std::move(value)) {
        validate(value_);
    }

    [[nodiscard]] const std::string& value() const noexcept {
        return value_;
    }

    [[nodiscard]] std::string_view view() const noexcept {
        return value_;
    }

    friend bool operator==(const FileName&, const FileName&) = default;

private:
    static void validate(const std::string_view value) {
        if (value.empty()) {
            throw StorageError(StorageErrorCode::invalid_file_name, "File name must not be empty.");
        }

        if (value == "." || value == "..") {
            throw StorageError(StorageErrorCode::invalid_file_name, "Relative path segments are not allowed.");
        }

        for (const char symbol : value) {
            if (symbol == '\\' || symbol == '/' || symbol == ':' || symbol == '\0') {
                throw StorageError(StorageErrorCode::invalid_file_name, "File name contains a forbidden character.");
            }
        }
    }

    std::string value_;
};

}  // namespace shared_file_storage::server::domain
