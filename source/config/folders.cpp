#include "config/folders.hpp"

#include "config/config.hpp"
#include "error.hpp"
#include "fslib.hpp"
#include "json.hpp"
#include "stringutil.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstring>
#include <mutex>

namespace
{
    /// @brief Where the list is kept on the SD card.
    constexpr const char *PATH_CONFIG_FOLDER = "sdmc:/config/JKSV";
    constexpr const char *PATH_FOLDERS_FILE  = "sdmc:/config/JKSV/Folders.json";

    /// @brief Keys used in the JSON file.
    constexpr const char *KEY_NAME = "name";
    constexpr const char *KEY_PATH = "path";

    /// @brief This is put in front of the backup directory names so they can't be confused with a game's.
    constexpr const char *PREFIX_DIRECTORY = "[SD] ";

    /// @brief Size of the buffer used for sanitizing names.
    constexpr size_t SIZE_NAME_BUFFER = 0x100;

    /// @brief Names created from a path longer than this use a hash instead.
    constexpr size_t SIZE_PATH_NAME_LIMIT = 80;

    /// @brief The actual list.
    std::vector<config::folders::Entry> s_entries{};

    /// @brief Whether or not the file was already read.
    bool s_loaded{};

    /// @brief Bumped every time the list changes.
    std::atomic<uint32_t> s_revision{};

    /// @brief Tasks and the main thread both touch the list.
    std::mutex s_listMutex{};
} // namespace

// Definitions at bottom.
static void load_list_if_needed();
static void save_list();
static std::string normalize_path(std::string_view path);
static bool equals_ignore_case(std::string_view a, std::string_view b) noexcept;
static bool is_same_or_inside(std::string_view path, std::string_view parent) noexcept;
static bool sanitize_name(const std::string &name, std::string &nameOut);
static std::string get_safe_name(const config::folders::Entry &entry);
static bool name_is_taken(const config::folders::Entry &entry);

std::vector<config::folders::Entry> config::folders::get_list()
{
    std::lock_guard listGuard{s_listMutex};
    load_list_if_needed();
    return s_entries;
}

uint32_t config::folders::get_revision() noexcept { return s_revision.load(); }

bool config::folders::is_allowed_path(std::string_view path)
{
    const std::string normalized = normalize_path(path);
    if (normalized.empty()) { return false; }

    // Only the SD card, and never its root.
    const fslib::Path fsPath{normalized};
    if (fsPath.get_device_name() != "sdmc" || fsPath.get_length() <= 1) { return false; }

    // Backups are written to the working directory. Overlapping it would mean backing up the backups.
    const std::string workDir = config::get_working_directory().string();
    return !is_same_or_inside(normalized, workDir) && !is_same_or_inside(workDir, normalized);
}

bool config::folders::is_registered(std::string_view path)
{
    const std::string normalized = normalize_path(path);
    if (normalized.empty()) { return false; }

    std::lock_guard listGuard{s_listMutex};
    load_list_if_needed();

    auto is_match = [&](const Entry &entry) { return equals_ignore_case(entry.path, normalized); };
    return std::find_if(s_entries.begin(), s_entries.end(), is_match) != s_entries.end();
}

config::folders::AddResult config::folders::add_folder(std::string_view name, std::string_view path)
{
    if (name.empty() || !config::folders::is_allowed_path(path)) { return AddResult::Invalid; }
    else if (config::folders::is_registered(path)) { return AddResult::Duplicate; }

    std::lock_guard listGuard{s_listMutex};
    load_list_if_needed();

    // Two folders sharing a name would end up sharing their backup directories too.
    const std::string baseName{name};
    Entry newEntry{.name = baseName, .path = normalize_path(path)};
    for (int i = 2; name_is_taken(newEntry) && i < 100; i++) { newEntry.name = baseName + " (" + std::to_string(i) + ")"; }
    if (name_is_taken(newEntry)) { return AddResult::Invalid; }

    s_entries.push_back(std::move(newEntry));
    save_list();
    ++s_revision;

    return AddResult::Added;
}

void config::folders::remove_folder(std::string_view path)
{
    const std::string normalized = normalize_path(path);

    std::lock_guard listGuard{s_listMutex};
    load_list_if_needed();

    auto is_match  = [&](const Entry &entry) { return equals_ignore_case(entry.path, normalized); };
    auto findEntry = std::find_if(s_entries.begin(), s_entries.end(), is_match);
    if (findEntry == s_entries.end()) { return; }

    s_entries.erase(findEntry);
    save_list();
    ++s_revision;
}

std::string config::folders::get_local_directory_name(const Entry &entry)
{
    return std::string{PREFIX_DIRECTORY} + get_safe_name(entry);
}

std::string config::folders::get_remote_directory_name(const Entry &entry, bool utf8)
{
    if (utf8) { return std::string{PREFIX_DIRECTORY} + entry.name; }
    return config::folders::get_local_directory_name(entry);
}

//                      ---- Static functions ----

static void load_list_if_needed()
{
    if (s_loaded) { return; }
    s_loaded = true;

    json::Object root = json::new_object(json_object_from_file, PATH_FOLDERS_FILE);
    if (!root || !json_object_is_type(root.get(), json_type_array)) { return; }

    const size_t count = json_object_array_length(root.get());
    for (size_t i = 0; i < count; i++)
    {
        json_object *element = json_object_array_get_idx(root.get(), i);
        if (!element || !json_object_is_type(element, json_type_object)) { continue; }

        json_object *name = json_object_object_get(element, KEY_NAME);
        json_object *path = json_object_object_get(element, KEY_PATH);
        if (!name || !path) { continue; }

        const char *nameString = json_object_get_string(name);
        const char *pathString = json_object_get_string(path);
        if (!nameString || !pathString || nameString[0] == '\0') { continue; }

        // This also takes care of trailing slashes from hand edited files.
        std::string normalized = normalize_path(pathString);
        if (normalized.empty()) { continue; }

        s_entries.push_back(config::folders::Entry{.name = nameString, .path = std::move(normalized)});
    }
}

static void save_list()
{
    json::Object root = json::new_object(json_object_new_array);
    if (!root) { return; }

    for (const config::folders::Entry &entry : s_entries)
    {
        json_object *element = json_object_new_object();
        json_object_object_add(element, KEY_NAME, json_object_new_string(entry.name.c_str()));
        json_object_object_add(element, KEY_PATH, json_object_new_string(entry.path.c_str()));
        json_object_array_add(root.get(), element);
    }

    // This file is meant to be easy to read and edit by hand too.
    int flags = JSON_C_TO_STRING_PRETTY;
#ifdef JSON_C_TO_STRING_NOSLASHESCAPE
    flags |= JSON_C_TO_STRING_NOSLASHESCAPE;
#endif

    const char *jsonString = json_object_to_json_string_ext(root.get(), flags);
    if (!jsonString) { return; }

    const fslib::Path configDir{PATH_CONFIG_FOLDER};
    const bool dirExists = fslib::directory_exists(configDir);
    if (!dirExists && error::fslib(fslib::create_directories_recursively(configDir))) { return; }

    const int64_t jsonLength = std::char_traits<char>::length(jsonString);
    fslib::File foldersFile{fslib::Path{PATH_FOLDERS_FILE}, FsOpenMode_Create | FsOpenMode_Write, jsonLength};
    if (error::fslib(foldersFile.is_open())) { return; }
    foldersFile.write(jsonString, jsonLength);
}

static std::string normalize_path(std::string_view path)
{
    // Needs a device to be a path fslib can use.
    if (path.find(':') == path.npos) { return {}; }

    const fslib::Path fsPath{path};
    if (!fsPath.is_valid()) { return {}; }
    return fsPath.string();
}

static bool equals_ignore_case(std::string_view a, std::string_view b) noexcept
{
    if (a.length() != b.length()) { return false; }

    auto same_char = [](unsigned char charA, unsigned char charB) { return std::tolower(charA) == std::tolower(charB); };
    return std::equal(a.begin(), a.end(), b.begin(), same_char);
}

static bool is_same_or_inside(std::string_view path, std::string_view parent) noexcept
{
    if (equals_ignore_case(path, parent)) { return true; }
    else if (path.length() <= parent.length() || parent.empty()) { return false; }

    // The parent needs to be followed by a slash, or "sdmc:/ab" would count as being inside of "sdmc:/a".
    const bool parentHasSlash = parent.back() == '/';
    const bool slashFollows   = parentHasSlash || path[parent.length()] == '/';
    return slashFollows && equals_ignore_case(path.substr(0, parent.length()), parent);
}

static bool sanitize_name(const std::string &name, std::string &nameOut)
{
    // The sanitizing function relies on the buffer being zeroed.
    char buffer[SIZE_NAME_BUFFER] = {0};
    const bool sanitized          = stringutil::sanitize_string_for_path(name.c_str(), buffer, SIZE_NAME_BUFFER);
    if (!sanitized || buffer[0] == '\0') { return false; }

    nameOut = buffer;
    return true;
}

static std::string get_safe_name(const config::folders::Entry &entry)
{
    // The name the user picked is used whenever possible.
    std::string safeName{};
    if (sanitize_name(entry.name, safeName)) { return safeName; }

    // If it can't be (it isn't ASCII), fall back to the path. sdmc:/switch/mgba -> switch_mgba.
    std::string fromPath{entry.path};
    const size_t deviceEnd = fromPath.find(":/");
    if (deviceEnd != fromPath.npos) { fromPath.erase(0, deviceEnd + 2); }
    std::replace(fromPath.begin(), fromPath.end(), '/', '_');
    if (fromPath.length() <= SIZE_PATH_NAME_LIMIT && sanitize_name(fromPath, safeName)) { return safeName; }

    // Last resort. FNV-1a of the path.
    uint32_t hash = 0x811C9DC5;
    for (const unsigned char character : entry.path)
    {
        hash ^= static_cast<uint32_t>(std::tolower(character));
        hash *= 0x01000193;
    }
    return stringutil::get_formatted_string("folder_%08X", hash);
}

static bool name_is_taken(const config::folders::Entry &entry)
{
    const std::string localName = config::folders::get_local_directory_name(entry);

    auto is_match = [&](const config::folders::Entry &current)
    {
        const std::string currentLocal = config::folders::get_local_directory_name(current);
        return equals_ignore_case(current.name, entry.name) || equals_ignore_case(currentLocal, localName);
    };
    return std::find_if(s_entries.begin(), s_entries.end(), is_match) != s_entries.end();
}
