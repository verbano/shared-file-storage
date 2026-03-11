#pragma once

#include <chrono>
#include <cstdint>

namespace shared_file_storage::server::domain {

struct StorageQuota {
    std::uint64_t max_size_bytes;

    [[nodiscard]] bool is_valid() const noexcept {
        return max_size_bytes > 0;
    }
};

struct RetentionPolicy {
    std::chrono::seconds max_file_age{std::chrono::seconds::zero()};

    [[nodiscard]] bool enabled() const noexcept {
        return max_file_age > std::chrono::seconds::zero();
    }
};

}  // namespace shared_file_storage::server::domain
