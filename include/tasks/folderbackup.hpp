#pragma once
#include "appstates/FolderBackupState.hpp"
#include "config/folders.hpp"
#include "remote/remote.hpp"
#include "sys/sys.hpp"

#include <string>

/// @brief Tasks for backing up and restoring folders on the SD card. Unless noted, these take FolderBackupState::DataStruct.
namespace tasks::folderbackup
{
    // clang-format off
    /// @brief Data struct for unregister_folder.
    struct UnregisterStruct : sys::Task::DataStruct
    {
        /// @brief Path of the folder to remove from the list.
        std::string path{};
    };
    // clang-format on

    /// @brief Points the remote storage at the directory used for the folder's backups, creating it if needed.
    /// @return True on success. False if the directory couldn't be found or created.
    bool enter_remote_directory(remote::Storage *remote, const config::folders::Entry &entry);

    /// @brief Creates a new backup of the folder.
    void create_new_backup_local(sys::threadpool::JobData taskData);
    void create_new_backup_remote(sys::threadpool::JobData taskData);

    /// @brief Overwrites a pre-existing backup with the folder as it is now.
    void overwrite_backup_local(sys::threadpool::JobData taskData);
    void overwrite_backup_remote(sys::threadpool::JobData taskData);

    /// @brief Restores a backup to the folder. Files in the backup overwrite the ones in the folder. Nothing is deleted.
    void restore_backup_local(sys::threadpool::JobData taskData);
    void restore_backup_remote(sys::threadpool::JobData taskData);

    /// @brief Deletes a backup.
    void delete_backup_local(sys::threadpool::JobData taskData);
    void delete_backup_remote(sys::threadpool::JobData taskData);

    /// @brief Uploads a local backup. Folder backups are compressed to a ZIP first.
    void upload_backup(sys::threadpool::JobData taskData);

    /// @brief Updates a backup that already exists on the remote storage with a local one.
    void patch_backup(sys::threadpool::JobData taskData);

    /// @brief Backs up every registered folder. This takes a plain sys::Task::DataStruct.
    void backup_all(sys::threadpool::JobData taskData);

    /// @brief Removes a folder from the list. This takes an UnregisterStruct.
    void unregister_folder(sys::threadpool::JobData taskData);
} // namespace tasks::folderbackup
