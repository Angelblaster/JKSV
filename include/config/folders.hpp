#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

/// @brief SD card folders registered by the user so they can be backed up like save data. Ex: emulator save folders.
/// @note The list is stored in sdmc:/config/JKSV/Folders.json as an array of {"name", "path"} objects.
namespace config::folders
{
    // clang-format off
    struct Entry
    {
        /// @brief Name shown in menus. This can be any UTF-8 text.
        std::string name{};

        /// @brief Full path of the folder on the SD card. Ex: sdmc:/switch/mgba
        std::string path{};
    };
    // clang-format on

    /// @brief Results for adding a folder to the list.
    enum class AddResult : uint8_t
    {
        Added,
        Invalid,
        Duplicate
    };

    /// @brief Returns a copy of the registered folders. The list is loaded from the SD card the first time it's needed.
    std::vector<Entry> get_list();

    /// @brief Returns a counter that changes every time the list does. Used by states to know when to refresh.
    uint32_t get_revision() noexcept;

    /// @brief Returns whether or not the path can be registered. The root of the SD card and anything that overlaps
    /// JKSV's working directory can't be, since the backups are written there.
    bool is_allowed_path(std::string_view path);

    /// @brief Returns whether or not the path is already in the list.
    bool is_registered(std::string_view path);

    /// @brief Registers a folder and saves the list.
    /// @param name Name to show in menus. A number is appended if it's already in use.
    /// @param path Full path of the folder.
    AddResult add_folder(std::string_view name, std::string_view path);

    /// @brief Removes the folder registered with path and saves the list. Backups that already exist aren't touched.
    void remove_folder(std::string_view path);

    /// @brief Returns the name of the directory the entry's backups are kept in inside of JKSV's working directory.
    /// @note This is always safe to use with the SD card.
    std::string get_local_directory_name(const Entry &entry);

    /// @brief Returns the name of the directory the entry's backups are kept in on the remote storage.
    /// @param utf8 Whether or not the remote storage supports UTF-8 names.
    std::string get_remote_directory_name(const Entry &entry, bool utf8);
} // namespace config::folders
