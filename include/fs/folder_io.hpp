#pragma once
#include "fslib.hpp"
#include "sys/sys.hpp"

/// @brief These are for backing up and restoring plain folders on the SD card. Unlike the save data functions, they don't
/// commit, they don't skip the save meta file, and they stop and report failure instead of silently skipping files.
namespace fs
{
    /// @brief Returns whether or not the path ends with .zip.
    bool has_zip_extension(const fslib::Path &path);

    /// @brief Recursively copies the contents of source into destination. Destination is created if needed.
    /// @return True if everything was copied. False if anything failed.
    /// @note Files that already exist in destination are overwritten. Nothing is deleted.
    bool copy_folder(const fslib::Path &source, const fslib::Path &destination, sys::ProgressTask *task = nullptr);

    /// @brief Compresses the contents of source to a new ZIP file.
    /// @return True if everything was added. False if anything failed.
    /// @note The names in the ZIP are relative to source and flagged as UTF-8.
    bool zip_folder(const fslib::Path &source, const fslib::Path &zipPath, sys::ProgressTask *task = nullptr);

    /// @brief Extracts the ZIP file to destination. Destination is created if needed.
    /// @return True if everything was extracted. False if anything failed.
    /// @note Files that already exist in destination are overwritten. Nothing is deleted.
    bool unzip_to_folder(const fslib::Path &zipPath, const fslib::Path &destination, sys::ProgressTask *task = nullptr);
} // namespace fs
