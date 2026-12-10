#include "fs/folder_io.hpp"

#include "config/config.hpp"
#include "error.hpp"
#include "fs/MiniUnzip.hpp"
#include "logging/logger.hpp"
#include "strings/strings.hpp"
#include "stringutil.hpp"

#include <algorithm>
#include <cctype>
#include <ctime>
#include <memory>
#include <minizip/zip.h>
#include <string>
#include <string_view>

namespace
{
    /// @brief Size of the buffer used for reading and writing files.
    constexpr size_t SIZE_FILE_BUFFER = 0x80000;

    /// @brief General purpose bit 11. This tells whatever opens the ZIP that the names inside are UTF-8. Without it,
    /// names that aren't ASCII (like ROMs with Korean or Japanese titles) come out as garbage on PC.
    constexpr uLong ZIP_FLAG_UTF8_NAMES = 1 << 11;

    /// @brief This is the same memory level minizip uses by default.
    constexpr int ZIP_MEMORY_LEVEL = 8;

    /// @brief Files this size and up need ZIP64 extensions.
    constexpr int64_t ZIP64_THRESHOLD = 0xFFFFFFFF;
} // namespace

// Definitions at bottom.
static bool copy_single_file(const fslib::Path &source, const fslib::Path &destination, sys::ProgressTask *task);
static bool open_zip_entry(zipFile zip, const char *name, int level, bool zip64);
static bool add_file_to_zip(zipFile zip, const fslib::Path &path, const char *name, int level, sys::ProgressTask *task);
static bool add_folder_to_zip(zipFile zip, const fslib::Path &folder, size_t rootLength, int level, sys::ProgressTask *task);
static bool is_safe_entry_name(std::string_view name) noexcept;
static bool ensure_directory(const fslib::Path &directory);

bool fs::has_zip_extension(const fslib::Path &path)
{
    static constexpr std::string_view EXTENSION = ".zip";

    const std::string pathString = path.string();
    if (pathString.length() <= EXTENSION.length()) { return false; }

    auto same_char              = [](unsigned char pathChar, unsigned char extChar) { return std::tolower(pathChar) == extChar; };
    const std::string_view tail = std::string_view{pathString}.substr(pathString.length() - EXTENSION.length());
    return std::equal(tail.begin(), tail.end(), EXTENSION.begin(), same_char);
}

bool fs::copy_folder(const fslib::Path &source, const fslib::Path &destination, sys::ProgressTask *task)
{
    fslib::Directory sourceDir{source};
    if (error::fslib(sourceDir.is_open()) || !ensure_directory(destination)) { return false; }

    for (const fslib::DirectoryEntry &entry : sourceDir)
    {
        const fslib::Path fullSource{source / entry};
        const fslib::Path fullDest{destination / entry};

        // Paths have a hard length limit and appending past it does nothing. Without this check, a path that's too long
        // would make this loop on the same folder forever.
        const bool sourceTooLong = fullSource.get_length() <= source.get_length();
        const bool destTooLong   = fullDest.get_length() <= destination.get_length();
        if (sourceTooLong || destTooLong)
        {
            logger::log("Error copying folder: path is too long: %s/%s", source.get_path(), entry.get_filename());
            return false;
        }

        const bool isDirectory = entry.is_directory();
        const bool dirCopied   = isDirectory && fs::copy_folder(fullSource, fullDest, task);
        const bool fileCopied  = !isDirectory && copy_single_file(fullSource, fullDest, task);
        if (!dirCopied && !fileCopied) { return false; }
    }

    return true;
}

bool fs::zip_folder(const fslib::Path &source, const fslib::Path &zipPath, sys::ProgressTask *task)
{
    const std::string zipString = zipPath.string();
    zipFile zip                 = zipOpen64(zipString.c_str(), APPEND_STATUS_CREATE);
    if (error::is_null(zip)) { return false; }

    // The names of the entries are cut down to what follows the source folder.
    const size_t rootLength = source.string().length();
    const int level         = config::get_by_key(config::keys::ZIP_COMPRESSION_LEVEL);
    const bool zipped       = add_folder_to_zip(zip, source, rootLength, level, task);
    const bool closed       = zipClose(zip, nullptr) == ZIP_OK;

    return zipped && closed;
}

bool fs::unzip_to_folder(const fslib::Path &zipPath, const fslib::Path &destination, sys::ProgressTask *task)
{
    fs::MiniUnzip unzip{zipPath};
    if (!unzip.is_open() || !ensure_directory(destination)) { return false; }

    const char *statusTemplate = strings::get_by_name(strings::names::IO_STATUSES, 2);
    auto buffer                = std::make_unique<sys::Byte[]>(SIZE_FILE_BUFFER);

    do {
        const std::string_view name = unzip.get_filename();
        if (!is_safe_entry_name(name))
        {
            logger::log("Error extracting ZIP: unsafe entry name: %s", unzip.get_filename());
            return false;
        }

        const fslib::Path fullPath{destination / name};
        if (fullPath.get_length() <= destination.get_length())
        {
            logger::log("Error extracting ZIP: path is too long: %s", unzip.get_filename());
            return false;
        }

        if (unzip.is_directory())
        {
            if (!ensure_directory(fullPath)) { return false; }
            continue;
        }

        // Not every ZIP has entries for its folders, so make sure the one this file goes in exists.
        const size_t lastSlash = fullPath.find_last_of('/');
        if (lastSlash != fullPath.NOT_FOUND && lastSlash > 0)
        {
            const fslib::Path parent{fullPath.sub_path(lastSlash)};
            if (!ensure_directory(parent)) { return false; }
        }

        const int64_t fileSize = unzip.get_uncompressed_size();
        fslib::File destFile{fullPath, FsOpenMode_Create | FsOpenMode_Write, fileSize};
        if (error::fslib(destFile.is_open()))
        {
            logger::log("Error extracting ZIP: couldn't create %s", unzip.get_filename());
            return false;
        }

        if (task)
        {
            std::string status = stringutil::get_formatted_string(statusTemplate, fullPath.get_filename());
            task->set_status(status);
            task->reset(static_cast<double>(fileSize));
        }

        for (int64_t offset = 0; offset < fileSize;)
        {
            const ssize_t readSize = unzip.read(buffer.get(), SIZE_FILE_BUFFER);
            if (readSize <= 0 || destFile.write(buffer.get(), readSize) != readSize)
            {
                logger::log("Error extracting ZIP: couldn't write %s", unzip.get_filename());
                return false;
            }

            offset += readSize;
            if (task) { task->update_current(static_cast<double>(offset)); }
        }
    } while (unzip.next_file());

    return true;
}

//                      ---- Static functions ----

static bool copy_single_file(const fslib::Path &source, const fslib::Path &destination, sys::ProgressTask *task)
{
    fslib::File sourceFile{source, FsOpenMode_Read};
    if (error::fslib(sourceFile.is_open()))
    {
        logger::log("Error copying folder: couldn't open %s", source.get_path());
        return false;
    }

    const int64_t fileSize = sourceFile.get_size();
    fslib::File destFile{destination, FsOpenMode_Create | FsOpenMode_Write, fileSize};
    if (error::fslib(destFile.is_open()))
    {
        logger::log("Error copying folder: couldn't create %s", destination.get_path());
        return false;
    }

    if (task)
    {
        const char *statusTemplate     = strings::get_by_name(strings::names::IO_STATUSES, 0);
        const std::string sourceString = source.string();
        std::string status             = stringutil::get_formatted_string(statusTemplate, sourceString.c_str());
        task->set_status(status);
        task->reset(static_cast<double>(fileSize));
    }

    auto buffer = std::make_unique<sys::Byte[]>(SIZE_FILE_BUFFER);
    for (int64_t offset = 0; offset < fileSize;)
    {
        const ssize_t readSize = sourceFile.read(buffer.get(), SIZE_FILE_BUFFER);
        if (readSize <= 0 || destFile.write(buffer.get(), readSize) != readSize)
        {
            logger::log("Error copying folder: couldn't copy %s", source.get_path());
            return false;
        }

        offset += readSize;
        if (task) { task->update_current(static_cast<double>(offset)); }
    }

    return true;
}

static bool open_zip_entry(zipFile zip, const char *name, int level, bool zip64)
{
    zip_fileinfo fileInfo{};

    const std::time_t currentTime = std::time(nullptr);
    const std::tm *local          = std::localtime(&currentTime);
    if (local)
    {
        fileInfo.tmz_date.tm_sec  = local->tm_sec;
        fileInfo.tmz_date.tm_min  = local->tm_min;
        fileInfo.tmz_date.tm_hour = local->tm_hour;
        fileInfo.tmz_date.tm_mday = local->tm_mday;
        fileInfo.tmz_date.tm_mon  = local->tm_mon;
        fileInfo.tmz_date.tm_year = local->tm_year + 1900;
    }

    // This is the long form of zipOpenNewFileInZip64. It's the only one that lets the flags be set.
    const int opened = zipOpenNewFileInZip4_64(zip,
                                               name,
                                               &fileInfo,
                                               nullptr,
                                               0,
                                               nullptr,
                                               0,
                                               nullptr,
                                               Z_DEFLATED,
                                               level,
                                               0,
                                               -MAX_WBITS,
                                               ZIP_MEMORY_LEVEL,
                                               Z_DEFAULT_STRATEGY,
                                               nullptr,
                                               0,
                                               0,
                                               ZIP_FLAG_UTF8_NAMES,
                                               zip64 ? 1 : 0);
    return opened == ZIP_OK;
}

static bool add_file_to_zip(zipFile zip, const fslib::Path &path, const char *name, int level, sys::ProgressTask *task)
{
    fslib::File sourceFile{path, FsOpenMode_Read};
    if (error::fslib(sourceFile.is_open()))
    {
        logger::log("Error compressing folder: couldn't open %s", path.get_path());
        return false;
    }

    const int64_t fileSize = sourceFile.get_size();
    if (!open_zip_entry(zip, name, level, fileSize >= ZIP64_THRESHOLD)) { return false; }

    if (task)
    {
        const char *statusTemplate   = strings::get_by_name(strings::names::IO_STATUSES, 1);
        const std::string pathString = path.string();
        std::string status           = stringutil::get_formatted_string(statusTemplate, pathString.c_str());
        task->set_status(status);
        task->reset(static_cast<double>(fileSize));
    }

    bool written = true;
    auto buffer  = std::make_unique<sys::Byte[]>(SIZE_FILE_BUFFER);
    for (int64_t offset = 0; offset < fileSize;)
    {
        const ssize_t readSize = sourceFile.read(buffer.get(), SIZE_FILE_BUFFER);
        if (readSize <= 0 || zipWriteInFileInZip(zip, buffer.get(), static_cast<unsigned int>(readSize)) != ZIP_OK)
        {
            logger::log("Error compressing folder: couldn't compress %s", path.get_path());
            written = false;
            break;
        }

        offset += readSize;
        if (task) { task->update_current(static_cast<double>(offset)); }
    }

    // The entry needs to be closed either way.
    const bool closed = zipCloseFileInZip(zip) == ZIP_OK;
    return written && closed;
}

static bool add_folder_to_zip(zipFile zip, const fslib::Path &folder, size_t rootLength, int level, sys::ProgressTask *task)
{
    fslib::Directory directory{folder};
    if (error::fslib(directory.is_open()))
    {
        logger::log("Error compressing folder: couldn't open %s", folder.get_path());
        return false;
    }

    for (const fslib::DirectoryEntry &entry : directory)
    {
        // Same as copying. If the path didn't get any longer, it hit the length limit.
        const fslib::Path fullPath{folder / entry};
        if (fullPath.get_length() <= folder.get_length())
        {
            logger::log("Error compressing folder: path is too long: %s/%s", folder.get_path(), entry.get_filename());
            return false;
        }

        // Cutting the root off leaves "/dir/file". The ZIP wants "dir/file".
        const std::string fullString = fullPath.string();
        if (fullString.length() <= rootLength) { return false; }

        std::string_view entryName = std::string_view{fullString}.substr(rootLength);
        while (!entryName.empty() && entryName.front() == '/') { entryName.remove_prefix(1); }
        if (entryName.empty()) { return false; }

        if (entry.is_directory())
        {
            // Folders get their own entry, ending with a slash, so empty ones aren't lost.
            const std::string directoryName = std::string{entryName} + "/";
            const bool opened               = open_zip_entry(zip, directoryName.c_str(), level, false);
            const bool closed               = opened && zipCloseFileInZip(zip) == ZIP_OK;
            if (!opened || !closed) { return false; }

            if (!add_folder_to_zip(zip, fullPath, rootLength, level, task)) { return false; }
        }
        // The view runs to the end of the string, so its data is null terminated.
        else if (!add_file_to_zip(zip, fullPath, entryName.data(), level, task)) { return false; }
    }

    return true;
}

static bool is_safe_entry_name(std::string_view name) noexcept
{
    // Nothing absolute and nothing that climbs out of the destination.
    if (name.empty() || name.front() == '/' || name.find(':') != name.npos) { return false; }

    for (size_t begin = 0; begin <= name.length();)
    {
        size_t end = name.find('/', begin);
        if (end == name.npos) { end = name.length(); }
        if (name.substr(begin, end - begin) == "..") { return false; }

        begin = end + 1;
    }

    return true;
}

static bool ensure_directory(const fslib::Path &directory)
{
    if (fslib::directory_exists(directory)) { return true; }
    return !error::fslib(fslib::create_directories_recursively(directory));
}
