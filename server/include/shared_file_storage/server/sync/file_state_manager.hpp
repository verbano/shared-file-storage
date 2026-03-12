#pragma once

#include "shared_file_storage/server/domain/domain.hpp"

#include <cstddef>
#include <mutex>
#include <optional>
#include <unordered_map>
#include <vector>

namespace shared_file_storage::server::sync {

using domain::FileName;
using domain::StorageExpected;

struct FileStateSnapshot {
    bool visible{false};
    bool upload_in_progress{false};
    bool delete_in_progress{false};
    std::size_t active_readers{0};
};

class FileStateManager {
public:
    class ReadLease;
    class WriteLease;
    class DeleteLease;

    FileStateManager() = default;

    [[nodiscard]] StorageExpected<void> register_available_file(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> register_available_files(const std::vector<FileName>& file_names);

    [[nodiscard]] StorageExpected<ReadLease> try_acquire_read(const FileName& file_name);
    [[nodiscard]] StorageExpected<WriteLease> try_acquire_write(const FileName& file_name);
    [[nodiscard]] StorageExpected<DeleteLease> try_acquire_delete(const FileName& file_name);

    [[nodiscard]] bool is_visible(const FileName& file_name) const;
    [[nodiscard]] std::vector<FileName> list_visible_files() const;
    [[nodiscard]] std::optional<FileStateSnapshot> inspect(const FileName& file_name) const;

private:
    struct FileState {
        bool visible{false};
        bool upload_in_progress{false};
        bool delete_in_progress{false};
        std::size_t active_readers{0};
    };

    class LeaseBase {
    public:
        LeaseBase() = default;
        LeaseBase(FileStateManager* owner, FileName file_name) noexcept;

        LeaseBase(LeaseBase&& other) noexcept;
        LeaseBase& operator=(LeaseBase&& other) noexcept = delete;

        LeaseBase(const LeaseBase&) = delete;
        LeaseBase& operator=(const LeaseBase&) = delete;

        ~LeaseBase() = default;

    protected:
        [[nodiscard]] FileStateManager* owner() const noexcept;
        [[nodiscard]] const FileName& file_name() const noexcept;
        [[nodiscard]] bool active() const noexcept;
        void reset() noexcept;

    private:
        FileStateManager* owner_{nullptr};
        std::optional<FileName> file_name_;
    };

public:
    class ReadLease final : public LeaseBase {
    public:
        ReadLease() = default;
        ReadLease(FileStateManager* owner, FileName file_name) noexcept;
        ReadLease(ReadLease&&) noexcept = default;
        ReadLease& operator=(ReadLease&&) noexcept = delete;

        ~ReadLease();
    };

    class WriteLease final : public LeaseBase {
    public:
        WriteLease() = default;
        WriteLease(FileStateManager* owner, FileName file_name) noexcept;
        WriteLease(WriteLease&&) noexcept = default;
        WriteLease& operator=(WriteLease&&) noexcept = delete;

        ~WriteLease();

        [[nodiscard]] StorageExpected<void> commit();
        [[nodiscard]] StorageExpected<void> cancel();

    private:
        bool finished_{false};
    };

    class DeleteLease final : public LeaseBase {
    public:
        DeleteLease() = default;
        DeleteLease(FileStateManager* owner, FileName file_name) noexcept;
        DeleteLease(DeleteLease&&) noexcept = default;
        DeleteLease& operator=(DeleteLease&&) noexcept = delete;

        ~DeleteLease();

        [[nodiscard]] StorageExpected<void> commit();
        [[nodiscard]] StorageExpected<void> cancel();

    private:
        bool finished_{false};
    };

    [[nodiscard]] StorageExpected<void> release_read(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> complete_write(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> cancel_write(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> complete_delete(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> cancel_delete(const FileName& file_name);

    [[nodiscard]] StorageExpected<void> ensure_state_exists_for_write(const FileName& file_name);
    [[nodiscard]] StorageExpected<void> erase_if_unused(const FileName& file_name);

    mutable std::mutex mutex_;
    std::unordered_map<std::string, FileState> states_;
};

}  // namespace shared_file_storage::server::sync
