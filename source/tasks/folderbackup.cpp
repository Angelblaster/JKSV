#include "tasks/folderbackup.hpp"

#include "config/config.hpp"
#include "error.hpp"
#include "fs/folder_io.hpp"
#include "fs/fs.hpp"
#include "logging/logger.hpp"
#include "strings/strings.hpp"
#include "stringutil.hpp"
#include "ui/PopMessageManager.hpp"

#include <string>
#include <string_view>
#include <vector>

namespace
{
    // This is used in various places for appending.
    constexpr const char *STRING_ZIP_EXT = ".zip";

    // Temporary files used for uploading and downloading.
    constexpr const char *PATH_TEMP_UPLOAD   = "sdmc:/jksv_folder_upload.zip";
    constexpr const char *PATH_TEMP_DOWNLOAD = "sdmc:/jksv_folder_download.zip";

    // I got tired of typing out the DEFAULT_TICKS.
    constexpr int POP_TICKS = ui::PopMessageManager::DEFAULT_TICKS;

    // Indexes of the strings used here. These make the code a bit easier to follow.
    enum BackupPops
    {
        POP_ERROR_OPENING_ZIP = 3,
        POP_ERROR_DELETING    = 4,
        POP_ERROR_CREATING    = 5,
        POP_ERROR_DOWNLOADING = 9,
        POP_ERROR_UPLOADING   = 10
    };

    enum FolderPops
    {
        POP_ERROR_RESTORING = 4,
        POP_BACKUP_ALL_DONE = 6
    };

    enum IoStatuses
    {
        STATUS_DELETING    = 3,
        STATUS_DOWNLOADING = 4,
        STATUS_UPLOADING   = 5
    };
} // namespace

// Definitions at bottom.
static void pop_message(std::string_view group, int index);
static void set_status(sys::Task *task, int index, const char *name);
static void delete_if_exists(const fslib::Path &filePath);
static bool delete_backup(const fslib::Path &path);
static bool backup_to_local(const fslib::Path &source, const fslib::Path &target, sys::ProgressTask *task);
static bool backup_to_remote(const fslib::Path &source,
                             const fslib::Path &localTarget,
                             const std::string &remoteName,
                             sys::ProgressTask *task);
static bool create_named_backup(const fslib::Path &source,
                                const fslib::Path &basePath,
                                const std::string &name,
                                bool remoteReady,
                                sys::ProgressTask *task);
static void auto_backup(FolderBackupState::TaskData taskData, sys::ProgressTask *task);

bool tasks::folderbackup::enter_remote_directory(remote::Storage *remote, const config::folders::Entry &entry)
{
    if (error::is_null(remote)) { return false; }

    // Everything is relative to the root.
    remote->return_to_root();

    const std::string dirName = config::folders::get_remote_directory_name(entry, remote->supports_utf8());
    const bool dirExists      = remote->directory_exists(dirName);
    const bool dirCreated     = !dirExists && remote->create_directory(dirName);
    if (!dirExists && !dirCreated) { return false; }

    const remote::Item *remoteDir = remote->get_directory_by_name(dirName);
    if (!remoteDir) { return false; }

    remote->change_directory(remoteDir);
    return true;
}

void tasks::folderbackup::create_new_backup_local(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    if (error::is_null(task)) { return; }

    // The function takes care of its own error messages.
    backup_to_local(castData->source, castData->path, task);

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::create_new_backup_remote(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    if (error::is_null(task)) { return; }

    backup_to_remote(castData->source, castData->path, castData->remoteName, task);

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::overwrite_backup_local(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    const fslib::Path &path          = castData->path;
    if (error::is_null(task)) { return; }

    // The old backup has to go first. The new one keeps its name and its type.
    if (!delete_backup(path)) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_DELETING); }
    else { backup_to_local(castData->source, path, task); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::overwrite_backup_remote(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    remote::Storage *remote          = remote::get_remote_storage();
    remote::Item *target             = castData->remoteItem;
    if (error::is_null(task)) { return; }
    else if (error::is_null({remote, target})) { TASK_FINISH_RETURN(task); }

    // Remote backups are always ZIP.
    const fslib::Path tempPath{PATH_TEMP_UPLOAD};
    if (!fs::zip_folder(castData->source, tempPath, task))
    {
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_CREATING);
        delete_if_exists(tempPath);
        TASK_FINISH_RETURN(task);
    }

    set_status(task, STATUS_UPLOADING, target->get_name().data());
    const bool patched = remote->patch_file(target, tempPath, task);
    delete_if_exists(tempPath);
    if (!patched) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_UPLOADING); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::restore_backup_local(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    const fslib::Path &source        = castData->source;
    const fslib::Path &path          = castData->path;
    if (error::is_null(task)) { return; }

    // A backup is either an unpacked folder or a ZIP.
    const bool isDir = fslib::directory_exists(path);
    const bool isZip = !isDir && fs::has_zip_extension(path);
    if (!isDir && !isZip)
    {
        pop_message(strings::names::FOLDERBACKUP_POPS, POP_ERROR_RESTORING);
        TASK_FINISH_RETURN(task);
    }

    // Back up what's about to be overwritten.
    const bool autoBackup = config::get_by_key(config::keys::AUTO_BACKUP_ON_RESTORE);
    if (autoBackup) { auto_backup(castData, task); }

    const bool restored = isDir ? fs::copy_folder(path, source, task) : fs::unzip_to_folder(path, source, task);
    if (!restored) { pop_message(strings::names::FOLDERBACKUP_POPS, POP_ERROR_RESTORING); }

    if (spawningState)
    {
        spawningState->folder_written();
        spawningState->refresh();
    }
    task->complete();
}

void tasks::folderbackup::restore_backup_remote(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    remote::Storage *remote          = remote::get_remote_storage();
    const remote::Item *target       = castData->remoteItem;
    if (error::is_null(task)) { return; }
    else if (error::is_null({remote, target})) { TASK_FINISH_RETURN(task); }

    // Download the backup first. The folder isn't touched unless this works.
    const fslib::Path tempPath{PATH_TEMP_DOWNLOAD};
    set_status(task, STATUS_DOWNLOADING, target->get_name().data());
    if (!remote->download_file(target, tempPath, task))
    {
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_DOWNLOADING);
        delete_if_exists(tempPath);
        TASK_FINISH_RETURN(task);
    }

    // Same goes for it actually being a ZIP with something inside.
    if (!fs::zip_has_contents(tempPath))
    {
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_OPENING_ZIP);
        delete_if_exists(tempPath);
        TASK_FINISH_RETURN(task);
    }

    // Uploading the auto backup can move the remote list around, so target can't be trusted after this point.
    const bool autoBackup = config::get_by_key(config::keys::AUTO_BACKUP_ON_RESTORE);
    if (autoBackup) { auto_backup(castData, task); }

    const bool restored = fs::unzip_to_folder(tempPath, castData->source, task);
    delete_if_exists(tempPath);
    if (!restored) { pop_message(strings::names::FOLDERBACKUP_POPS, POP_ERROR_RESTORING); }

    if (spawningState)
    {
        spawningState->folder_written();
        spawningState->refresh();
    }
    task->complete();
}

void tasks::folderbackup::delete_backup_local(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::Task *task                  = castData->task;
    FolderBackupState *spawningState = castData->spawningState;
    const fslib::Path &path          = castData->path;
    if (error::is_null(task)) { return; }

    // Status. This is basically a flash most of the time.
    {
        const std::string pathString = path.string();
        set_status(task, STATUS_DELETING, pathString.c_str());
    }

    bool deleted{};
    const bool trashEnabled = config::get_by_key(config::keys::ENABLE_TRASH_BIN);
    if (trashEnabled)
    {
        const bool isDir = fslib::directory_exists(path);
        const fslib::Path newPath{config::get_working_directory() / "_TRASH_" / path.get_filename()};
        deleted = isDir ? fslib::rename_directory(path, newPath) : fslib::rename_file(path, newPath);
    }
    else { deleted = delete_backup(path); }

    if (!deleted) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_DELETING); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::delete_backup_remote(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::Task *task                  = castData->task;
    FolderBackupState *spawningState = castData->spawningState;
    remote::Storage *remote          = remote::get_remote_storage();
    remote::Item *target             = castData->remoteItem;
    if (error::is_null(task)) { return; }
    else if (error::is_null({remote, target})) { TASK_FINISH_RETURN(task); }

    set_status(task, STATUS_DELETING, target->get_name().data());
    if (!remote->delete_item(target)) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_DELETING); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::upload_backup(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    remote::Storage *remote          = remote::get_remote_storage();
    const fslib::Path &path          = castData->path;
    if (error::is_null(task)) { return; }
    else if (error::is_null(remote)) { TASK_FINISH_RETURN(task); }

    // Folder backups are compressed to a temporary ZIP first. The remote copy is always <name>.zip.
    const bool isFolder = fslib::directory_exists(path);
    std::string remoteName{path.get_filename()};
    if (isFolder) { remoteName += STRING_ZIP_EXT; }

    const fslib::Path tempPath{PATH_TEMP_UPLOAD};
    if (isFolder && !fs::zip_folder(path, tempPath, task))
    {
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_CREATING);
        delete_if_exists(tempPath);
        TASK_FINISH_RETURN(task);
    }

    // The backup menu should've made sure the remote is pointing to the correct location.
    set_status(task, STATUS_UPLOADING, remoteName.c_str());
    const bool uploaded = remote->upload_file(isFolder ? tempPath : path, remoteName, task);
    if (isFolder) { delete_if_exists(tempPath); }
    if (!uploaded) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_UPLOADING); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::patch_backup(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<FolderBackupState::DataStruct>(taskData);

    sys::ProgressTask *task          = static_cast<sys::ProgressTask *>(castData->task);
    FolderBackupState *spawningState = castData->spawningState;
    remote::Storage *remote          = remote::get_remote_storage();
    remote::Item *remoteItem         = castData->remoteItem;
    const fslib::Path &path          = castData->path;
    if (error::is_null(task)) { return; }
    else if (error::is_null({remote, remoteItem})) { TASK_FINISH_RETURN(task); }

    // Same as a new upload. Folders are compressed first.
    const bool isFolder = fslib::directory_exists(path);
    const fslib::Path tempPath{PATH_TEMP_UPLOAD};
    if (isFolder && !fs::zip_folder(path, tempPath, task))
    {
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_CREATING);
        delete_if_exists(tempPath);
        TASK_FINISH_RETURN(task);
    }

    set_status(task, STATUS_UPLOADING, remoteItem->get_name().data());
    const bool patched = remote->patch_file(remoteItem, isFolder ? tempPath : path, task);
    if (isFolder) { delete_if_exists(tempPath); }
    if (!patched) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_UPLOADING); }

    if (spawningState) { spawningState->refresh(); }
    task->complete();
}

void tasks::folderbackup::backup_all(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<sys::Task::DataStruct>(taskData);

    sys::ProgressTask *task = static_cast<sys::ProgressTask *>(castData->task);
    if (error::is_null(task)) { return; }

    remote::Storage *remote = remote::get_remote_storage();
    const bool autoUpload   = config::get_by_key(config::keys::AUTO_UPLOAD);
    const bool toRemote     = autoUpload && remote;
    const fslib::Path workDir{config::get_working_directory()};

    int backedUp{};
    int failed{};
    const std::vector<config::folders::Entry> folders = config::folders::get_list();
    for (const config::folders::Entry &entry : folders)
    {
        // Folders that are gone or empty are just skipped. That's not a failure.
        const fslib::Path source{entry.path};
        const bool allowed = config::folders::is_allowed_path(entry.path);
        const bool hasData = allowed && fslib::directory_exists(source) && fs::directory_has_contents(source);
        if (!hasData) { continue; }

        if (toRemote && !tasks::folderbackup::enter_remote_directory(remote, entry))
        {
            logger::log("Error backing up %s: couldn't open the remote directory.", entry.path.c_str());
            ++failed;
            continue;
        }

        const fslib::Path basePath{workDir / config::folders::get_local_directory_name(entry)};
        const std::string name = stringutil::get_date_string();
        if (create_named_backup(source, basePath, name, toRemote, task)) { ++backedUp; }
        else { ++failed; }
    }

    // Leave the remote where everything else expects it to be.
    if (remote) { remote->return_to_root(); }

    {
        const char *popFormat = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, POP_BACKUP_ALL_DONE);
        std::string popDone   = stringutil::get_formatted_string(popFormat, backedUp, failed);
        ui::PopMessageManager::push_message(POP_TICKS, popDone);
    }

    task->complete();
}

void tasks::folderbackup::unregister_folder(sys::threadpool::JobData taskData)
{
    auto castData = std::static_pointer_cast<tasks::folderbackup::UnregisterStruct>(taskData);

    sys::Task *task = castData->task;
    if (error::is_null(task)) { return; }

    // The state that spawned this notices the list changed on its own.
    config::folders::remove_folder(castData->path);

    task->complete();
}

//                      ---- Static functions ----

static void pop_message(std::string_view group, int index)
{
    const char *message = strings::get_by_name(group, index);
    if (!message) { return; }
    ui::PopMessageManager::push_message(POP_TICKS, message);
}

static void set_status(sys::Task *task, int index, const char *name)
{
    const char *statusFormat = strings::get_by_name(strings::names::IO_STATUSES, index);
    if (!task || !statusFormat || !name) { return; }

    std::string status = stringutil::get_formatted_string(statusFormat, name);
    task->set_status(status);
}

static void delete_if_exists(const fslib::Path &filePath)
{
    if (fslib::file_exists(filePath)) { error::fslib(fslib::delete_file(filePath)); }
}

static bool delete_backup(const fslib::Path &path)
{
    const bool isDir = fslib::directory_exists(path);
    return isDir ? fslib::delete_directory_recursively(path) : fslib::delete_file(path);
}

static bool backup_to_local(const fslib::Path &source, const fslib::Path &target, sys::ProgressTask *task)
{
    // ZIPs need the directory they're going in to exist. Folder backups create what they need as they go.
    const bool isZip       = fs::has_zip_extension(target);
    const size_t lastSlash = target.find_last_of('/');
    if (isZip && lastSlash != target.NOT_FOUND && lastSlash > 0)
    {
        const fslib::Path parent{target.sub_path(lastSlash)};
        const bool parentExists = fslib::directory_exists(parent);
        if (!parentExists) { error::fslib(fslib::create_directories_recursively(parent)); }
    }

    // If a folder backup with this name was already there, it's left alone if this fails. It was a good backup before.
    const bool folderExisted = !isZip && fslib::directory_exists(target);

    const bool created = isZip ? fs::zip_folder(source, target, task) : fs::copy_folder(source, target, task);
    if (created) { return true; }

    // Half of a backup shouldn't be left behind looking like a good one.
    if (isZip) { delete_if_exists(target); }
    else if (!folderExisted && fslib::directory_exists(target)) { error::fslib(fslib::delete_directory_recursively(target)); }

    pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_CREATING);
    return false;
}

static bool backup_to_remote(const fslib::Path &source,
                             const fslib::Path &localTarget,
                             const std::string &remoteName,
                             sys::ProgressTask *task)
{
    remote::Storage *remote = remote::get_remote_storage();
    if (error::is_null(remote)) { return false; }

    // The remote copy is always a ZIP. The local copy is only made if it's kept, and it's a ZIP or an unpacked folder
    // depending on what its path says.
    const bool keepLocal  = config::get_by_key(config::keys::KEEP_LOCAL_BACKUPS);
    const bool localIsZip = keepLocal && fs::has_zip_extension(localTarget);
    if (keepLocal && !backup_to_local(source, localTarget, task)) { return false; }

    // A local ZIP is uploaded as is. Anything else gets a temporary one.
    const fslib::Path tempPath{PATH_TEMP_UPLOAD};
    if (!localIsZip && !fs::zip_folder(source, tempPath, task))
    {
        delete_if_exists(tempPath);
        pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_CREATING);
        return false;
    }

    set_status(task, STATUS_UPLOADING, remoteName.c_str());
    const bool uploaded = remote->upload_file(localIsZip ? localTarget : tempPath, remoteName, task);
    if (!localIsZip) { delete_if_exists(tempPath); }
    if (!uploaded) { pop_message(strings::names::BACKUPMENU_POPS, POP_ERROR_UPLOADING); }

    return uploaded;
}

static bool create_named_backup(const fslib::Path &source,
                                const fslib::Path &basePath,
                                const std::string &name,
                                bool remoteReady,
                                sys::ProgressTask *task)
{
    // The remote is only used if the caller made sure it's pointing at the folder's directory.
    remote::Storage *remote = remoteReady ? remote::get_remote_storage() : nullptr;
    const bool autoUpload   = config::get_by_key(config::keys::AUTO_UPLOAD);
    const bool exportZip    = config::get_by_key(config::keys::EXPORT_TO_ZIP);

    // ZIP export only decides the local format. Remote backups are always ZIP.
    const std::string localName = exportZip ? name + STRING_ZIP_EXT : name;
    const fslib::Path localTarget{basePath / localName};

    if (autoUpload && remote) { return backup_to_remote(source, localTarget, name + STRING_ZIP_EXT, task); }
    return backup_to_local(source, localTarget, task);
}

static void auto_backup(FolderBackupState::TaskData taskData, sys::ProgressTask *task)
{
    // There's nothing to protect if the folder is missing or empty.
    const fslib::Path &source = taskData->source;
    if (!fslib::directory_exists(source) || !fs::directory_has_contents(source)) { return; }

    const std::string name = "AUTO - " + stringutil::get_date_string();
    create_named_backup(source, taskData->basePath, name, taskData->remoteReady, task);
}
