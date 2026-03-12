#include "shared_file_storage/server/domain/storage_error.hpp"
#include "shared_file_storage/server/service/file_storage_service.hpp"
#include "shared_file_storage/server/service/retention_cleanup_service.hpp"
#include "shared_file_storage/server/storage/filesystem_storage_backend.hpp"

#include <gtest/gtest.h>

#include <barrier>
#include <filesystem>
#include <random>
#include <span>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

namespace {

using namespace shared_file_storage::server;

class TempDirectory {
public:
    TempDirectory() {
        const auto suffix = random_suffix();
        path_ = std::filesystem::temp_directory_path() / ("shared-file-storage-tests-" + suffix);
        std::filesystem::create_directories(path_);
    }

    ~TempDirectory() {
        std::error_code error_code;
        std::filesystem::remove_all(path_, error_code);
    }

    [[nodiscard]] const std::filesystem::path& path() const noexcept {
        return path_;
    }

private:
    static std::string random_suffix() {
        std::random_device device;
        std::mt19937_64 generator(device());
        std::uniform_int_distribution<unsigned long long> distribution;
        return std::to_string(distribution(generator));
    }

    std::filesystem::path path_;
};

class FileStorageServiceTest : public ::testing::Test {
protected:
    FileStorageServiceTest()
        : backend_(storage::FilesystemStorageConfig{
              .root_directory = temp_directory_.path(),
          }),
          service_(
              backend_,
              state_manager_,
              service::FileStorageServiceConfig{
                  .quota = domain::StorageQuota{.max_size_bytes = 1024 * 1024},
              }
          ) {
    }

    static std::vector<std::byte> bytes_from_string(const std::string& value) {
        std::vector<std::byte> result(value.size());
        for (std::size_t i = 0; i < value.size(); ++i) {
            result[i] = static_cast<std::byte>(value[i]);
        }

        return result;
    }

    static std::string string_from_bytes(const std::vector<std::byte>& value) {
        std::string result(value.size(), '\0');
        for (std::size_t i = 0; i < value.size(); ++i) {
            result[i] = static_cast<char>(value[i]);
        }

        return result;
    }

    domain::FileMetadata upload_file(const std::string& name, const std::string& payload) {
        auto upload = service_.begin_upload(domain::UploadRequest{
            .file_name = domain::FileName(name),
            .total_size_bytes = payload.size(),
            .overwrite_mode = domain::OverwriteMode::reject_existing,
        });
        if (!upload.has_value()) {
            ADD_FAILURE() << upload.error().what();
            return {
                .name = domain::FileName("dummy.txt"),
                .size_bytes = 0,
                .last_modified_at = std::chrono::system_clock::now(),
            };
        }

        const auto bytes = bytes_from_string(payload);
        auto write_result = upload->write_chunk(std::span<const std::byte>(bytes.data(), bytes.size()));
        if (!write_result.has_value()) {
            ADD_FAILURE() << write_result.error().what();
            return {
                .name = domain::FileName("dummy.txt"),
                .size_bytes = 0,
                .last_modified_at = std::chrono::system_clock::now(),
            };
        }

        auto metadata = upload->commit();
        if (!metadata.has_value()) {
            ADD_FAILURE() << metadata.error().what();
            return {
                .name = domain::FileName("dummy.txt"),
                .size_bytes = 0,
                .last_modified_at = std::chrono::system_clock::now(),
            };
        }

        return metadata.value();
    }

    [[nodiscard]] const std::filesystem::path& root_path() const noexcept {
        return temp_directory_.path();
    }

    TempDirectory temp_directory_;
    storage::FilesystemStorageBackend backend_;
    sync::FileStateManager state_manager_;
    service::FileStorageService service_;
};

TEST_F(FileStorageServiceTest, ParallelReadsAreAllowed) {
    upload_file("alpha.txt", "parallel-read");

    std::barrier sync_point(3);
    std::string first_result;
    std::string second_result;

    auto reader = [&](std::string& output) {
        auto download = service_.open_download(domain::FileName("alpha.txt"));
        ASSERT_TRUE(download.has_value()) << download.error().what();
        sync_point.arrive_and_wait();

        auto chunk = download->read_next(1024);
        ASSERT_TRUE(chunk.has_value()) << chunk.error().what();
        output = string_from_bytes(chunk.value());
        sync_point.arrive_and_wait();
    };

    std::thread first(reader, std::ref(first_result));
    std::thread second(reader, std::ref(second_result));

    sync_point.arrive_and_wait();
    sync_point.arrive_and_wait();
    first.join();
    second.join();

    EXPECT_EQ(first_result, "parallel-read");
    EXPECT_EQ(second_result, "parallel-read");
}

TEST_F(FileStorageServiceTest, WriteIsBlockedWhileReadIsActive) {
    upload_file("shared.txt", "original");

    auto download = service_.open_download(domain::FileName("shared.txt"));
    ASSERT_TRUE(download.has_value()) << download.error().what();

    auto overwrite = service_.begin_upload(domain::UploadRequest{
        .file_name = domain::FileName("shared.txt"),
        .total_size_bytes = 7,
        .overwrite_mode = domain::OverwriteMode::replace_existing,
    });

    ASSERT_FALSE(overwrite.has_value());
    EXPECT_EQ(overwrite.error().code(), domain::StorageErrorCode::overwrite_conflict);
}

TEST_F(FileStorageServiceTest, SecondWriteIsRejected) {
    auto first_upload = service_.begin_upload(domain::UploadRequest{
        .file_name = domain::FileName("busy.txt"),
        .total_size_bytes = 8,
        .overwrite_mode = domain::OverwriteMode::reject_existing,
    });
    ASSERT_TRUE(first_upload.has_value()) << first_upload.error().what();

    auto second_upload = service_.begin_upload(domain::UploadRequest{
        .file_name = domain::FileName("busy.txt"),
        .total_size_bytes = 8,
        .overwrite_mode = domain::OverwriteMode::reject_existing,
    });

    ASSERT_FALSE(second_upload.has_value());
    EXPECT_EQ(second_upload.error().code(), domain::StorageErrorCode::upload_in_progress);
}

TEST_F(FileStorageServiceTest, DeleteIsBlockedWhileReadIsActive) {
    upload_file("locked.txt", "payload");

    auto download = service_.open_download(domain::FileName("locked.txt"));
    ASSERT_TRUE(download.has_value()) << download.error().what();

    auto deletion = service_.delete_file(domain::FileName("locked.txt"));
    ASSERT_FALSE(deletion.has_value());
    EXPECT_EQ(deletion.error().code(), domain::StorageErrorCode::file_busy);
}

TEST_F(FileStorageServiceTest, IncompleteUploadIsHiddenAndBlocked) {
    auto upload = service_.begin_upload(domain::UploadRequest{
        .file_name = domain::FileName("partial.txt"),
        .total_size_bytes = 10,
        .overwrite_mode = domain::OverwriteMode::reject_existing,
    });
    ASSERT_TRUE(upload.has_value()) << upload.error().what();

    const auto bytes = bytes_from_string("12345");
    auto write_result = upload->write_chunk(std::span<const std::byte>(bytes.data(), bytes.size()));
    ASSERT_TRUE(write_result.has_value()) << write_result.error().what();

    auto files = service_.list_files();
    ASSERT_TRUE(files.has_value()) << files.error().what();
    EXPECT_TRUE(files->empty());

    auto download = service_.open_download(domain::FileName("partial.txt"));
    ASSERT_FALSE(download.has_value());
    EXPECT_EQ(download.error().code(), domain::StorageErrorCode::file_not_ready);

    auto deletion = service_.delete_file(domain::FileName("partial.txt"));
    ASSERT_FALSE(deletion.has_value());
    EXPECT_EQ(deletion.error().code(), domain::StorageErrorCode::file_busy);

    auto cancel_result = upload->cancel();
    ASSERT_TRUE(cancel_result.has_value()) << cancel_result.error().what();
}

TEST_F(FileStorageServiceTest, ResumeUploadContinuesFromPreviousOffset) {
    {
        auto upload = service_.begin_upload(domain::UploadRequest{
            .file_name = domain::FileName("resume.txt"),
            .total_size_bytes = 6,
            .overwrite_mode = domain::OverwriteMode::reject_existing,
        });
        ASSERT_TRUE(upload.has_value()) << upload.error().what();

        const auto bytes = bytes_from_string("abc");
        auto write_result = upload->write_chunk(std::span<const std::byte>(bytes.data(), bytes.size()));
        ASSERT_TRUE(write_result.has_value()) << write_result.error().what();
    }

    auto resumed = service_.resume_upload(domain::UploadRequest{
        .file_name = domain::FileName("resume.txt"),
        .total_size_bytes = 6,
        .overwrite_mode = domain::OverwriteMode::reject_existing,
    });
    ASSERT_TRUE(resumed.has_value()) << resumed.error().what();
    EXPECT_EQ(resumed->session().committed_bytes, 3);

    const auto remaining = bytes_from_string("def");
    auto write_result = resumed->write_chunk(std::span<const std::byte>(remaining.data(), remaining.size()));
    ASSERT_TRUE(write_result.has_value()) << write_result.error().what();

    auto metadata = resumed->commit();
    ASSERT_TRUE(metadata.has_value()) << metadata.error().what();

    auto download = service_.open_download(domain::FileName("resume.txt"));
    ASSERT_TRUE(download.has_value()) << download.error().what();

    auto chunk = download->read_next(16);
    ASSERT_TRUE(chunk.has_value()) << chunk.error().what();
    EXPECT_EQ(string_from_bytes(chunk.value()), "abcdef");
}

TEST_F(FileStorageServiceTest, CleanupDeletesOnlyExpiredAndSkipsBusyFiles) {
    upload_file("old.txt", "expired");
    upload_file("busy.txt", "busydata");
    upload_file("fresh.txt", "fresh");

    const auto old_timestamp = std::filesystem::file_time_type::clock::now() - std::chrono::hours(2);
    std::filesystem::last_write_time(root_path() / "old.txt", old_timestamp);
    std::filesystem::last_write_time(root_path() / "busy.txt", old_timestamp);

    auto busy_download = service_.open_download(domain::FileName("busy.txt"));
    ASSERT_TRUE(busy_download.has_value()) << busy_download.error().what();

    service::RetentionCleanupService cleanup(
        service_,
        domain::RetentionPolicy{.max_file_age = std::chrono::minutes(10)},
        std::chrono::milliseconds(50)
    );

    auto result = cleanup.run_cleanup_now();
    ASSERT_TRUE(result.has_value()) << result.error().what();

    ASSERT_EQ(result->deleted_files.size(), 1);
    EXPECT_EQ(result->deleted_files.front().value(), "old.txt");
    ASSERT_EQ(result->skipped_busy_files.size(), 1);
    EXPECT_EQ(result->skipped_busy_files.front().value(), "busy.txt");
    EXPECT_TRUE(result->failed_files.empty());

    auto files = service_.list_files();
    ASSERT_TRUE(files.has_value()) << files.error().what();
    EXPECT_EQ(files->size(), 2);
}

}  // namespace
