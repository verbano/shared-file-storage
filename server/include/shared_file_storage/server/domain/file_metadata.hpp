#pragma once

#include "shared_file_storage/server/domain/file_name.hpp"

#include <chrono>
#include <cstdint>

namespace shared_file_storage::server::domain {

using FileSize = std::uint64_t;
using FileOffset = std::uint64_t;
using FileTimestamp = std::chrono::time_point<std::chrono::system_clock>;

struct FileMetadata {
    FileName name;
    FileSize size_bytes;
    FileTimestamp last_modified_at;
};

enum class OverwriteMode {
    reject_existing,
    replace_existing,
};

struct UploadRequest {
    FileName file_name;
    FileSize total_size_bytes;
    OverwriteMode overwrite_mode{OverwriteMode::reject_existing};
};

struct UploadSession {
    FileName file_name;
    FileSize total_size_bytes;
    FileOffset committed_bytes;
};

struct DownloadSession {
    FileName file_name;
    FileSize total_size_bytes;
    FileOffset next_offset;
};

}  // namespace shared_file_storage::server::domain
