#include "shared_file_storage/server/sync/file_state_manager.hpp"

#include "shared_file_storage/server/domain/storage_error.hpp"

#include <mutex>

namespace shared_file_storage::server::sync {

namespace {

using domain::StorageError;
using domain::StorageErrorCode;

StorageError busy_error(const char* message) {
    return StorageError(StorageErrorCode::file_busy, message);
}

}  // namespace

FileStateManager::LeaseBase::LeaseBase(FileStateManager* owner, FileName file_name) noexcept
    : owner_(owner),
      file_name_(std::move(file_name)) {
}

FileStateManager::LeaseBase::LeaseBase(LeaseBase&& other) noexcept
    : owner_(other.owner_),
      file_name_(std::move(other.file_name_)) {
    other.reset();
}

FileStateManager* FileStateManager::LeaseBase::owner() const noexcept {
    return owner_;
}

const FileName& FileStateManager::LeaseBase::file_name() const noexcept {
    return *file_name_;
}

bool FileStateManager::LeaseBase::active() const noexcept {
    return owner_ != nullptr && file_name_.has_value();
}

void FileStateManager::LeaseBase::reset() noexcept {
    owner_ = nullptr;
    file_name_.reset();
}

FileStateManager::ReadLease::ReadLease(FileStateManager* owner, FileName file_name) noexcept
    : LeaseBase(owner, std::move(file_name)) {
}

FileStateManager::ReadLease::~ReadLease() {
    if (!active()) {
        return;
    }

    static_cast<void>(owner()->release_read(file_name()));
    reset();
}

FileStateManager::WriteLease::WriteLease(FileStateManager* owner, FileName file_name) noexcept
    : LeaseBase(owner, std::move(file_name)) {
}

FileStateManager::WriteLease::~WriteLease() {
    if (!active() || finished_) {
        return;
    }

    static_cast<void>(owner()->cancel_write(file_name()));
    reset();
}

StorageExpected<void> FileStateManager::WriteLease::commit() {
    if (!active() || finished_) {
        return {};
    }

    auto result = owner()->complete_write(file_name());
    if (result) {
        finished_ = true;
        reset();
    }

    return result;
}

StorageExpected<void> FileStateManager::WriteLease::cancel() {
    if (!active() || finished_) {
        return {};
    }

    auto result = owner()->cancel_write(file_name());
    if (result) {
        finished_ = true;
        reset();
    }

    return result;
}

FileStateManager::DeleteLease::DeleteLease(FileStateManager* owner, FileName file_name) noexcept
    : LeaseBase(owner, std::move(file_name)) {
}

FileStateManager::DeleteLease::~DeleteLease() {
    if (!active() || finished_) {
        return;
    }

    static_cast<void>(owner()->cancel_delete(file_name()));
    reset();
}

StorageExpected<void> FileStateManager::DeleteLease::commit() {
    if (!active() || finished_) {
        return {};
    }

    auto result = owner()->complete_delete(file_name());
    if (result) {
        finished_ = true;
        reset();
    }

    return result;
}

StorageExpected<void> FileStateManager::DeleteLease::cancel() {
    if (!active() || finished_) {
        return {};
    }

    auto result = owner()->cancel_delete(file_name());
    if (result) {
        finished_ = true;
        reset();
    }

    return result;
}

StorageExpected<void> FileStateManager::register_available_file(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    auto& state = states_[file_name.value()];
    if (state.upload_in_progress || state.delete_in_progress || state.active_readers > 0) {
        return std::unexpected(busy_error("Cannot register file as available while it is busy."));
    }

    state.visible = true;
    return {};
}

StorageExpected<void> FileStateManager::register_available_files(const std::vector<FileName>& file_names) {
    for (const auto& file_name : file_names) {
        if (auto result = register_available_file(file_name); !result) {
            return result;
        }
    }

    return {};
}

StorageExpected<FileStateManager::ReadLease> FileStateManager::try_acquire_read(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end()) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File is not available for reading."));
    }

    auto& state = it->second;
    if (state.upload_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_ready, "File upload is not complete yet."));
    }

    if (state.delete_in_progress) {
        return std::unexpected(busy_error("File is being deleted."));
    }

    if (!state.visible) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File is not available for reading."));
    }

    state.active_readers += 1;
    return ReadLease(this, FileName(file_name.value()));
}

StorageExpected<FileStateManager::WriteLease> FileStateManager::try_acquire_write(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    if (auto result = ensure_state_exists_for_write(file_name); !result) {
        return std::unexpected(result.error());
    }

    auto& state = states_.at(file_name.value());
    if (state.upload_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::upload_in_progress, "Upload for this file is already in progress."));
    }

    if (state.delete_in_progress || state.active_readers > 0) {
        return std::unexpected(StorageError(StorageErrorCode::overwrite_conflict, "File cannot be overwritten while it is being used."));
    }

    state.visible = false;
    state.upload_in_progress = true;
    return WriteLease(this, FileName(file_name.value()));
}

StorageExpected<FileStateManager::DeleteLease> FileStateManager::try_acquire_delete(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end()) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File is not available for deletion."));
    }

    auto& state = it->second;
    if (state.upload_in_progress || state.active_readers > 0 || state.delete_in_progress) {
        return std::unexpected(busy_error("File is busy and cannot be deleted."));
    }

    if (!state.visible) {
        return std::unexpected(StorageError(StorageErrorCode::file_not_found, "File is not available for deletion."));
    }

    state.visible = false;
    state.delete_in_progress = true;
    return DeleteLease(this, FileName(file_name.value()));
}

bool FileStateManager::is_visible(const FileName& file_name) const {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    return it != states_.end() && it->second.visible;
}

std::vector<FileName> FileStateManager::list_visible_files() const {
    std::lock_guard lock(mutex_);

    std::vector<FileName> result;
    result.reserve(states_.size());
    for (const auto& [raw_name, state] : states_) {
        if (state.visible) {
            result.emplace_back(raw_name);
        }
    }

    return result;
}

std::optional<FileStateSnapshot> FileStateManager::inspect(const FileName& file_name) const {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end()) {
        return std::nullopt;
    }

    return FileStateSnapshot{
        .visible = it->second.visible,
        .upload_in_progress = it->second.upload_in_progress,
        .delete_in_progress = it->second.delete_in_progress,
        .active_readers = it->second.active_readers,
    };
}

StorageExpected<void> FileStateManager::release_read(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end() || it->second.active_readers == 0) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Read lease state is corrupted."));
    }

    it->second.active_readers -= 1;
    return erase_if_unused(file_name);
}

StorageExpected<void> FileStateManager::complete_write(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end() || !it->second.upload_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Write lease state is corrupted."));
    }

    it->second.upload_in_progress = false;
    it->second.visible = true;
    return {};
}

StorageExpected<void> FileStateManager::cancel_write(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end() || !it->second.upload_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Write lease state is corrupted."));
    }

    it->second.upload_in_progress = false;
    it->second.visible = false;
    return erase_if_unused(file_name);
}

StorageExpected<void> FileStateManager::complete_delete(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end() || !it->second.delete_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Delete lease state is corrupted."));
    }

    states_.erase(it);
    return {};
}

StorageExpected<void> FileStateManager::cancel_delete(const FileName& file_name) {
    std::lock_guard lock(mutex_);

    const auto it = states_.find(file_name.value());
    if (it == states_.end() || !it->second.delete_in_progress) {
        return std::unexpected(StorageError(StorageErrorCode::internal_error, "Delete lease state is corrupted."));
    }

    it->second.delete_in_progress = false;
    it->second.visible = true;
    return {};
}

StorageExpected<void> FileStateManager::ensure_state_exists_for_write(const FileName& file_name) {
    if (states_.contains(file_name.value())) {
        return {};
    }

    states_.emplace(file_name.value(), FileState{});
    return {};
}

StorageExpected<void> FileStateManager::erase_if_unused(const FileName& file_name) {
    const auto it = states_.find(file_name.value());
    if (it == states_.end()) {
        return {};
    }

    if (!it->second.visible && !it->second.upload_in_progress && !it->second.delete_in_progress && it->second.active_readers == 0) {
        states_.erase(it);
    }

    return {};
}

}  // namespace shared_file_storage::server::sync
