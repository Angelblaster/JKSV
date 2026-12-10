#include "appstates/FolderBackupState.hpp"

#include "appstates/ConfirmState.hpp"
#include "appstates/ProgressState.hpp"
#include "config/config.hpp"
#include "error.hpp"
#include "fs/folder_io.hpp"
#include "fs/fs.hpp"
#include "graphics/colors.hpp"
#include "input.hpp"
#include "keyboard/keyboard.hpp"
#include "strings/strings.hpp"
#include "stringutil.hpp"
#include "tasks/folderbackup.hpp"

#include <array>
#include <cstdio>
#include <cstring>

namespace
{
    // Zip extension because it's used in multiple spots.
    constexpr const char *STRING_ZIP_EXT = ".zip";

    // I got tired of typing out the DEFAULT_TICKS.
    constexpr int POP_TICKS = ui::PopMessageManager::DEFAULT_TICKS;
} // namespace

//                      ---- Construction ----

FolderBackupState::FolderBackupState(const config::folders::Entry &entry)
    : m_entry(entry)
    , m_sourcePath(entry.path)
    , m_directoryPath(config::get_working_directory() / config::folders::get_local_directory_name(entry))
    , m_dataStruct(std::make_shared<FolderBackupState::DataStruct>())
    , m_controlGuide(strings::get_by_name(strings::names::CONTROL_GUIDES, 2))
{
    FolderBackupState::initialize_static_members();
    FolderBackupState::initialize_remote_storage();
    FolderBackupState::ensure_target_directory();
    FolderBackupState::initialize_task_data();
    FolderBackupState::initialize_info_string();
    FolderBackupState::folder_written();
    FolderBackupState::refresh();
}

//                      ---- Public functions ----

void FolderBackupState::update()
{
    // Grab focus once and only once.
    const bool hasFocus = BaseState::has_focus();

    // Update the panel first.
    sm_slidePanel->update(hasFocus);

    // If the panel is closed, deactivate. If it's not open yet, there's nothing else to do.
    if (sm_slidePanel->is_closed())
    {
        FolderBackupState::deactivate_state();
        return;
    }
    else if (!sm_slidePanel->is_open()) { return; }

    // Grab the currently selected index.
    int selected{};
    {
        std::lock_guard menuGuard{sm_menuMutex};
        selected = sm_backupMenu->get_selected();
    }

    // Input bools.
    const bool aPressed  = input::button_pressed(HidNpadButton_A);
    const bool bPressed  = input::button_pressed(HidNpadButton_B);
    const bool xPressed  = input::button_pressed(HidNpadButton_X);
    const bool yPressed  = input::button_pressed(HidNpadButton_Y);
    const bool zrPressed = input::button_pressed(HidNpadButton_ZR);

    // Conditions.
    const bool newSelected     = selected == 0;
    const bool newBackup       = aPressed && newSelected && m_folderHasData;
    const bool overwriteBackup = aPressed && !newSelected && m_folderHasData;
    const bool restoreBackup   = yPressed && !newSelected;
    const bool deleteBackup    = xPressed && !newSelected;
    const bool uploadBackup    = zrPressed && !newSelected;
    const bool popEmpty        = aPressed && !m_folderHasData;

    if (newBackup) { FolderBackupState::name_and_create_backup(); }
    else if (overwriteBackup) { FolderBackupState::confirm_overwrite(); }
    else if (restoreBackup) { FolderBackupState::confirm_restore(); }
    else if (deleteBackup) { FolderBackupState::confirm_delete(); }
    else if (uploadBackup) { FolderBackupState::upload_backup(); }
    else if (popEmpty) { FolderBackupState::pop_folder_empty(); }
    else if (bPressed) { sm_slidePanel->close(); }

    // Lock and update the menu.
    std::lock_guard menuGuard{sm_menuMutex};
    sm_backupMenu->update(hasFocus);
}

void FolderBackupState::render()
{
    // Line render coords.
    static constexpr int LINE_X   = 10;
    static constexpr int LINE_A_Y = 42;
    static constexpr int LINE_B_Y = 648;

    static constexpr int CONTROL_X = 32;
    static constexpr int CONTROL_Y = 673;

    // Clear the render target.
    sm_slidePanel->clear_target();

    // Grab whether or not the state has focus and the render target for the panel.
    const bool hasFocus        = BaseState::has_focus();
    sdl::SharedTexture &target = sm_slidePanel->get_target();

    // Render the top, bottom lines. Control guide string.
    sdl::render_line(target, LINE_X, LINE_A_Y, sm_panelWidth - LINE_X, LINE_A_Y, colors::WHITE);
    sdl::render_line(target, LINE_X, LINE_B_Y, sm_panelWidth - LINE_X, LINE_B_Y, colors::WHITE);
    sdl::text::render(target, CONTROL_X, CONTROL_Y, 22, sdl::text::NO_WRAP, colors::WHITE, m_controlGuide);

    // This is the target for the menu so it can't render outside of the lines above.
    sm_menuRenderTarget->clear(colors::TRANSPARENT);

    // Lock and render the menu.
    {
        std::lock_guard menuGuard{sm_menuMutex};
        sm_backupMenu->render(sm_menuRenderTarget, hasFocus);
    }

    // Render the menu target to the slide panel target.
    sm_menuRenderTarget->render(target, 0, 43);

    // Finally, render the target to the screen.
    sm_slidePanel->render(sdl::Texture::Null, hasFocus);
}

void FolderBackupState::refresh()
{
    // Grab pointer to remote service.
    remote::Storage *remote = FolderBackupState::get_remote();

    // Re-open and refresh the local listing. It's fine if this fails. The directory might not exist yet.
    const bool localExists = fslib::directory_exists(m_directoryPath);
    if (localExists) { m_directoryListing.open(m_directoryPath); }
    const bool hasLocal = localExists && m_directoryListing.is_open();

    // Lock the menu.
    std::lock_guard menuGuard{sm_menuMutex};

    // Clear the menu and the entry array.
    sm_backupMenu->reset();
    m_menuEntries.clear();

    // Grab the "New" string and add it & it's NULL entry in the vector.
    const char *optionNew = strings::get_by_name(strings::names::BACKUPMENU_MENU, 0);
    sm_backupMenu->add_option(optionNew);
    m_menuEntries.push_back({MenuEntryType::Null, 0});

    // Remote->Local.
    if (remote)
    {
        const std::string_view prefix = remote->get_prefix();
        remote->get_directory_listing(m_remoteListing);
        int index{};
        for (const remote::Item *item : m_remoteListing)
        {
            const std::string_view name = item->get_name();
            const std::string option    = stringutil::get_formatted_string("%s %s", prefix.data(), name.data());

            sm_backupMenu->add_option(option);
            m_menuEntries.push_back({MenuEntryType::Remote, index++});
        }
    }
    else { m_remoteListing.clear(); }

    if (!hasLocal) { return; }

    int index{};
    for (const fslib::DirectoryEntry &entry : m_directoryListing)
    {
        sm_backupMenu->add_option(entry.get_filename());
        m_menuEntries.push_back({MenuEntryType::Local, index++});
    }
}

void FolderBackupState::folder_written()
{
    // The folder might not even exist. Ex: A new SD card that's about to have its backups restored.
    m_folderHasData = fslib::directory_exists(m_sourcePath) && fs::directory_has_contents(m_sourcePath);
}

//                      ---- Private functions ----

void FolderBackupState::initialize_static_members()
{
    if (sm_backupMenu && sm_slidePanel && sm_menuRenderTarget && sm_panelWidth) { return; }

    sm_panelWidth       = sdl::text::get_width(22, m_controlGuide) + 64;
    sm_backupMenu       = ui::Menu::create(8, 8, sm_panelWidth - 16, 22, 600);
    sm_slidePanel       = ui::SlideOutPanel::create(sm_panelWidth, ui::SlideOutPanel::Side::Right);
    sm_menuRenderTarget = sdl::TextureManager::load("folderBackupMenuTarget", sm_panelWidth, 600, SDL_TEXTUREACCESS_TARGET);
}

void FolderBackupState::ensure_target_directory()
{
    // If backups are uploaded and not kept, don't bother.
    const remote::Storage *remote = FolderBackupState::get_remote();
    const bool autoUpload         = config::get_by_key(config::keys::AUTO_UPLOAD);
    const bool keepLocal          = config::get_by_key(config::keys::KEEP_LOCAL_BACKUPS);
    const bool directoryNeeded    = (!remote || !autoUpload || keepLocal) && !fslib::directory_exists(m_directoryPath);
    const bool directoryFailed    = directoryNeeded && error::fslib(fslib::create_directories_recursively(m_directoryPath));
    if (directoryNeeded && directoryFailed)
    {
        const char *popFailed = strings::get_by_name(strings::names::BACKUPMENU_POPS, 12);
        ui::PopMessageManager::push_message(POP_TICKS, popFailed);
    }
}

void FolderBackupState::initialize_remote_storage()
{
    remote::Storage *remote = remote::get_remote_storage();
    if (!remote) { return; }

    // If this fails, the remote is put back at its root and not used by this state at all.
    m_remoteReady = tasks::folderbackup::enter_remote_directory(remote, m_entry);
    if (!m_remoteReady) { remote->return_to_root(); }
}

remote::Storage *FolderBackupState::get_remote() const noexcept
{
    return m_remoteReady ? remote::get_remote_storage() : nullptr;
}

void FolderBackupState::initialize_task_data()
{
    // The other members are set upon actions being taken.
    m_dataStruct->source        = m_sourcePath;
    m_dataStruct->basePath      = m_directoryPath;
    m_dataStruct->spawningState = this;
    m_dataStruct->remoteReady   = m_remoteReady;
}

void FolderBackupState::initialize_info_string()
{
    const std::string infoString = stringutil::get_formatted_string("`%s` - %s", m_entry.name.c_str(), m_entry.path.c_str());
    m_titleScroll = ui::TextScroll::create(infoString, 8, 8, sm_panelWidth - 16, 30, 22, colors::WHITE, colors::TRANSPARENT);

    sm_slidePanel->push_new_element(m_titleScroll);
}

void FolderBackupState::name_and_create_backup()
{
    // Size of the buffer for naming backups.
    static constexpr size_t SIZE_NAME_LENGTH = 0x80;

    // Remote storage pointer. This is only used for testing if it's valid at this point.
    remote::Storage *remote = FolderBackupState::get_remote();

    // Config needed. ZIP export only decides the local format. Remote backups are always ZIP.
    const bool autoName   = config::get_by_key(config::keys::AUTO_NAME_BACKUPS);
    const bool autoUpload = config::get_by_key(config::keys::AUTO_UPLOAD);
    const bool exportZip  = config::get_by_key(config::keys::EXPORT_TO_ZIP);

    // Whether or not we should skip the keyboard.
    const bool zrHeld    = input::button_held(HidNpadButton_ZR);
    const bool autoNamed = autoName || zrHeld;

    // This is the buffer for naming. There's no user here, so it's just the date.
    char name[SIZE_NAME_LENGTH + 1] = {0};
    {
        const std::string date = stringutil::get_date_string();
        std::snprintf(name, SIZE_NAME_LENGTH, "%s", date.c_str());
    }

    // Dictionary entries for the keyboard.
    keyboard::Dictionary dictionary{};
    {
        const std::array<std::string, 6> dictionaryStrings = {
            stringutil::get_date_string(stringutil::DateFormat::Year_Month_Day),
            stringutil::get_date_string(stringutil::DateFormat::Year_Day_Month),
            stringutil::get_date_string(stringutil::DateFormat::YearMonthDay),
            stringutil::get_date_string(stringutil::DateFormat::YearDayMonth),
            stringutil::get_date_string(stringutil::DateFormat::AscTime),
            STRING_ZIP_EXT};

        for (const std::string_view word : dictionaryStrings) { dictionary.add_word_to_list(word); }
    }

    const char *keyboardHeader = strings::get_by_name(strings::names::KEYBOARD, 0);
    const bool named =
        autoNamed || keyboard::get_input(SwkbdType_QWERTY, name, keyboardHeader, name, SIZE_NAME_LENGTH, dictionary);
    if (!named) { return; }

    // Check for the zip extension.
    const bool hasZipExt = std::strstr(name, STRING_ZIP_EXT);

    // The remote copy is always a ZIP, so its name always gets the extension.
    std::string remoteName{name};
    if (!hasZipExt) { remoteName += STRING_ZIP_EXT; }

    // The local copy is a folder unless ZIP export is enabled or the extension was typed.
    const bool needsZip = !hasZipExt && exportZip;
    if (needsZip) { std::strncat(name, STRING_ZIP_EXT, SIZE_NAME_LENGTH - std::strlen(name)); }

    m_dataStruct->path = m_directoryPath / name;

    if (autoUpload && remote)
    {
        m_dataStruct->remoteName = std::move(remoteName);
        ProgressState::create_push_fade(tasks::folderbackup::create_new_backup_remote, m_dataStruct);
    }
    else { ProgressState::create_push_fade(tasks::folderbackup::create_new_backup_local, m_dataStruct); }
}

void FolderBackupState::confirm_overwrite()
{
    // Grab selected index and entry.
    const int selected     = sm_backupMenu->get_selected();
    const MenuEntry &entry = m_menuEntries.at(selected);

    // Whether or not holding is required.
    const bool holdRequired = config::get_by_key(config::keys::HOLD_FOR_OVERWRITE);

    // Template/format for the confirmation.
    const char *confirmTemplate = strings::get_by_name(strings::names::BACKUPMENU_CONFS, 0);

    if (entry.type == MenuEntryType::Remote)
    {
        m_dataStruct->remoteItem = m_remoteListing.at(entry.index);
        const char *itemName     = m_dataStruct->remoteItem->get_name().data();
        std::string query        = stringutil::get_formatted_string(confirmTemplate, itemName);

        ConfirmProgress::create_push_fade(query,
                                          holdRequired,
                                          tasks::folderbackup::overwrite_backup_remote,
                                          nullptr,
                                          m_dataStruct);
    }
    else if (entry.type == MenuEntryType::Local)
    {
        m_dataStruct->path     = m_directoryPath / m_directoryListing[entry.index];
        const char *targetName = m_directoryListing[entry.index].get_filename();
        std::string query      = stringutil::get_formatted_string(confirmTemplate, targetName);

        ConfirmProgress::create_push_fade(query,
                                          holdRequired,
                                          tasks::folderbackup::overwrite_backup_local,
                                          nullptr,
                                          m_dataStruct);
    }
}

void FolderBackupState::confirm_restore()
{
    // Grab selected index and entry.
    const int selected     = sm_backupMenu->get_selected();
    const MenuEntry &entry = m_menuEntries.at(selected);

    // Whether or not holding is required.
    const bool holdRequired = config::get_by_key(config::keys::HOLD_FOR_RESTORATION);

    // Template for confirmation string.
    const char *confirmTemplate = strings::get_by_name(strings::names::BACKUPMENU_CONFS, 1);

    if (entry.type == MenuEntryType::Local)
    {
        // Target path we're working with.
        fslib::Path target{m_directoryPath / m_directoryListing[entry.index]};

        // Check if it's a directory. Ensure it has contents either way.
        const bool targetIsDirectory = fslib::directory_exists(target);
        const bool backupIsGood      = targetIsDirectory ? fs::directory_has_contents(target) : fs::zip_has_contents(target);
        if (!backupIsGood)
        {
            const char *popEmpty = strings::get_by_name(strings::names::BACKUPMENU_POPS, 1);
            ui::PopMessageManager::push_message(POP_TICKS, popEmpty);
            return;
        }

        m_dataStruct->path = std::move(target);

        const char *targetName = m_directoryListing[entry.index].get_filename();
        std::string query      = stringutil::get_formatted_string(confirmTemplate, targetName);

        ConfirmProgress::create_push_fade(query,
                                          holdRequired,
                                          tasks::folderbackup::restore_backup_local,
                                          nullptr,
                                          m_dataStruct);
    }
    else if (entry.type == MenuEntryType::Remote)
    {
        remote::Item *target = m_remoteListing.at(entry.index);
        std::string query    = stringutil::get_formatted_string(confirmTemplate, target->get_name().data());

        m_dataStruct->remoteItem = target;

        ConfirmProgress::create_push_fade(query,
                                          holdRequired,
                                          tasks::folderbackup::restore_backup_remote,
                                          nullptr,
                                          m_dataStruct);
    }
}

void FolderBackupState::confirm_delete()
{
    // Grab the selected index and entry.
    const int selected     = sm_backupMenu->get_selected();
    const MenuEntry &entry = m_menuEntries.at(selected);

    // Whether or not holding is required.
    const bool holdRequired = config::get_by_key(config::keys::HOLD_FOR_DELETION);

    // Template for the confirmation string.
    const char *confirmTemplate = strings::get_by_name(strings::names::BACKUPMENU_CONFS, 2);

    if (entry.type == MenuEntryType::Local)
    {
        m_dataStruct->path = m_directoryPath / m_directoryListing[entry.index];

        const char *targetName = m_directoryListing[entry.index].get_filename();
        std::string query      = stringutil::get_formatted_string(confirmTemplate, targetName);

        ConfirmTask::create_push_fade(query, holdRequired, tasks::folderbackup::delete_backup_local, nullptr, m_dataStruct);
    }
    else if (entry.type == MenuEntryType::Remote)
    {
        m_dataStruct->remoteItem = m_remoteListing.at(entry.index);
        const char *itemName     = m_dataStruct->remoteItem->get_name().data();
        std::string query        = stringutil::get_formatted_string(confirmTemplate, itemName);

        ConfirmTask::create_push_fade(query, holdRequired, tasks::folderbackup::delete_backup_remote, nullptr, m_dataStruct);
    }
}

void FolderBackupState::upload_backup()
{
    // Grab pointer to remote. Don't continue if it's not valid.
    remote::Storage *remote = FolderBackupState::get_remote();
    if (!remote) { return; }

    // Grab index, entry. If it isn't local, it can't be uploaded.
    const int selected     = sm_backupMenu->get_selected();
    const MenuEntry &entry = m_menuEntries.at(selected);
    if (entry.type != MenuEntryType::Local) { return; }

    // Our final target.
    fslib::Path target{m_directoryPath / m_directoryListing[entry.index]};

    // Folder backups are compressed to a temporary ZIP by the task, so the remote copy is always <name>.zip.
    const bool isDir = fslib::directory_exists(target);
    if (isDir && !fs::directory_has_contents(target))
    {
        const char *popEmpty = strings::get_by_name(strings::names::BACKUPMENU_POPS, 1);
        ui::PopMessageManager::push_message(POP_TICKS, popEmpty);
        return;
    }

    std::string remoteName{target.get_filename()};
    if (isDir) { remoteName += STRING_ZIP_EXT; }

    // Move our final path to our data struct.
    m_dataStruct->path = std::move(target);

    // If the remote name already exists, patch. If not, new upload.
    const bool exists = remote->file_exists(remoteName);
    if (exists)
    {
        // This is needed, since we're patching and overwriting something.
        const bool holdRequired = config::get_by_key(config::keys::HOLD_FOR_OVERWRITE);

        // The patch task reads the item from the data struct, so it has to be set here.
        remote::Item *remoteItem = remote->get_file_by_name(remoteName);
        if (!remoteItem) { return; }
        m_dataStruct->remoteItem = remoteItem;

        const char *queryFormat = strings::get_by_name(strings::names::BACKUPMENU_CONFS, 0);
        std::string query       = stringutil::get_formatted_string(queryFormat, remoteItem->get_name().data());

        ConfirmProgress::create_push_fade(query, holdRequired, tasks::folderbackup::patch_backup, nullptr, m_dataStruct);
    }
    else { ProgressState::create_push_fade(tasks::folderbackup::upload_backup, m_dataStruct); }
}

void FolderBackupState::pop_folder_empty()
{
    const char *popEmpty = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 3);
    ui::PopMessageManager::push_message(POP_TICKS, popEmpty);
}

void FolderBackupState::deactivate_state()
{
    sm_slidePanel->clear_elements();
    sm_slidePanel->reset();
    sm_backupMenu->reset();

    remote::Storage *remote = FolderBackupState::get_remote();
    if (remote) { remote->return_to_root(); }

    BaseState::deactivate();
}
