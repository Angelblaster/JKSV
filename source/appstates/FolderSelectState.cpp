#include "appstates/FolderSelectState.hpp"

#include "appstates/ConfirmState.hpp"
#include "appstates/FolderBackupState.hpp"
#include "appstates/FolderPickerState.hpp"
#include "graphics/colors.hpp"
#include "input.hpp"
#include "strings/strings.hpp"
#include "stringutil.hpp"
#include "tasks/folderbackup.hpp"
#include "ui/PopMessageManager.hpp"

#include <algorithm>
#include <string>
#include <string_view>

namespace
{
    // This target is shared by a lot of states.
    constexpr std::string_view SECONDARY_TARGET = "SecondaryTarget";

    // I got tired of typing out the DEFAULT_TICKS.
    constexpr int POP_TICKS = ui::PopMessageManager::DEFAULT_TICKS;
} // namespace

//                      ---- Construction ----

FolderSelectState::FolderSelectState()
    : m_folderMenu(ui::Menu::create(32, 10, 1000, 23, 555))
    , m_renderTarget(sdl::TextureManager::load(SECONDARY_TARGET, 1080, 555, SDL_TEXTUREACCESS_TARGET))
    , m_controlGuide(ui::ControlGuide::create(strings::get_by_name(strings::names::FOLDERBACKUP_GUIDES, 0)))
{
    FolderSelectState::refresh();
}

//                      ---- Public functions ----

void FolderSelectState::update()
{
    // The folder picker and the unregister task both change the list. This catches either one.
    if (m_revision != config::folders::get_revision()) { FolderSelectState::refresh(); }

    const bool hasFocus = BaseState::has_focus();
    const bool aPressed = input::button_pressed(HidNpadButton_A);
    const bool bPressed = input::button_pressed(HidNpadButton_B);
    const bool xPressed = input::button_pressed(HidNpadButton_X);
    const bool yPressed = input::button_pressed(HidNpadButton_Y);

    m_folderMenu->update(hasFocus);

    if (aPressed) { FolderSelectState::open_selected(); }
    else if (xPressed) { FolderSelectState::confirm_unregister(); }
    else if (yPressed) { FolderSelectState::confirm_backup_all(); }
    else if (bPressed) { BaseState::deactivate(); }

    m_controlGuide->update(hasFocus);
}

void FolderSelectState::sub_update() { m_controlGuide->sub_update(); }

void FolderSelectState::render()
{
    const bool hasFocus = BaseState::has_focus();

    // This is rendered on top of the extras menu, so the target is cleared to the background color to cover it up.
    m_renderTarget->clear(colors::CLEAR_COLOR);
    m_folderMenu->render(m_renderTarget, hasFocus);
    m_renderTarget->render(sdl::Texture::Null, 201, 91);
    m_controlGuide->render(sdl::Texture::Null, hasFocus);
}

//                      ---- Private functions ----

void FolderSelectState::refresh()
{
    m_revision = config::folders::get_revision();
    m_folders  = config::folders::get_list();

    const int previousSelected = m_folderMenu->get_selected();
    m_folderMenu->reset();

    // The first option is always the one for registering a new folder.
    m_folderMenu->add_option(strings::get_by_name(strings::names::FOLDERBACKUP_MENU, 1));
    for (const config::folders::Entry &entry : m_folders)
    {
        std::string option = stringutil::get_formatted_string("%s  -  %s", entry.name.c_str(), entry.path.c_str());
        m_folderMenu->add_option(option);
    }

    // Try to keep the cursor where it was.
    const int lastOption = static_cast<int>(m_folders.size());
    m_folderMenu->set_selected(std::min(previousSelected, lastOption));
}

void FolderSelectState::open_selected()
{
    const int selected = m_folderMenu->get_selected();
    if (selected == 0)
    {
        FolderPickerState::create_and_push();
        return;
    }

    const int index = selected - 1;
    if (index >= static_cast<int>(m_folders.size())) { return; }

    // This can only fail if the file was edited by hand or the working directory was moved.
    const config::folders::Entry &entry = m_folders[index];
    if (!config::folders::is_allowed_path(entry.path))
    {
        const char *popNotAllowed = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 1);
        ui::PopMessageManager::push_message(POP_TICKS, popNotAllowed);
        return;
    }

    FolderBackupState::create_and_push(entry);
}

void FolderSelectState::confirm_unregister()
{
    const int index = m_folderMenu->get_selected() - 1;
    if (index < 0 || index >= static_cast<int>(m_folders.size())) { return; }

    const config::folders::Entry &entry = m_folders[index];

    auto taskData  = std::make_shared<tasks::folderbackup::UnregisterStruct>();
    taskData->path = entry.path;

    const char *queryFormat = strings::get_by_name(strings::names::FOLDERBACKUP_CONFS, 0);
    std::string query       = stringutil::get_formatted_string(queryFormat, entry.name.c_str());

    ConfirmTask::create_push_fade(query, false, tasks::folderbackup::unregister_folder, nullptr, taskData);
}

void FolderSelectState::confirm_backup_all()
{
    if (m_folders.empty())
    {
        const char *popNoFolders = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 5);
        ui::PopMessageManager::push_message(POP_TICKS, popNoFolders);
        return;
    }

    auto taskData     = std::make_shared<sys::Task::DataStruct>();
    const char *query = strings::get_by_name(strings::names::FOLDERBACKUP_CONFS, 1);

    ConfirmProgress::create_push_fade(query, false, tasks::folderbackup::backup_all, nullptr, taskData);
}
