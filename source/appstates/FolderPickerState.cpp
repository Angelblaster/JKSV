#include "appstates/FolderPickerState.hpp"

#include "config/folders.hpp"
#include "graphics/colors.hpp"
#include "input.hpp"
#include "keyboard/keyboard.hpp"
#include "strings/strings.hpp"
#include "stringutil.hpp"
#include "ui/PopMessageManager.hpp"

#include <cstring>

namespace
{
    // This target is shared by a lot of states.
    constexpr std::string_view SECONDARY_TARGET = "SecondaryTarget";

    // The picker never leaves the SD card.
    constexpr std::string_view PATH_ROOT = "sdmc:/";

    // Paths have a hard limit. This leaves some room for the files inside too.
    constexpr size_t SIZE_PATH_LIMIT = 0x280;

    // Size of the buffer for naming folders. Names can take up to three bytes per character.
    constexpr size_t SIZE_NAME_LENGTH = 0x100;

    // I got tired of typing out the DEFAULT_TICKS.
    constexpr int POP_TICKS = ui::PopMessageManager::DEFAULT_TICKS;

    // Indexes of the options that are always there.
    enum
    {
        OPTION_REGISTER = 0,
        OPTION_PARENT   = 1
    };
} // namespace

//                      ---- Construction ----

FolderPickerState::FolderPickerState()
    : m_currentPath(PATH_ROOT)
    , m_directoryMenu(ui::Menu::create(32, 10, 1000, 23, 555))
    , m_renderTarget(sdl::TextureManager::load(SECONDARY_TARGET, 1080, 555, SDL_TEXTUREACCESS_TARGET))
    , m_controlGuide(ui::ControlGuide::create(strings::get_by_name(strings::names::FOLDERBACKUP_GUIDES, 1)))
{
    FolderPickerState::load_directory();
}

//                      ---- Public functions ----

void FolderPickerState::update()
{
    const bool hasFocus     = BaseState::has_focus();
    const bool aPressed     = input::button_pressed(HidNpadButton_A);
    const bool bPressed     = input::button_pressed(HidNpadButton_B);
    const bool xPressed     = input::button_pressed(HidNpadButton_X);
    const bool minusPressed = input::button_pressed(HidNpadButton_Minus);

    m_directoryMenu->update(hasFocus);

    if (aPressed) { FolderPickerState::enter_selected(); }
    else if (xPressed) { FolderPickerState::register_current(); }
    else if (bPressed) { FolderPickerState::up_one_directory(); }
    else if (minusPressed) { BaseState::deactivate(); }

    m_controlGuide->update(hasFocus);
}

void FolderPickerState::sub_update() { m_controlGuide->sub_update(); }

void FolderPickerState::render()
{
    const bool hasFocus = BaseState::has_focus();

    // This is rendered on top of the folder list, so the target is cleared to the background color to cover it up.
    m_renderTarget->clear(colors::CLEAR_COLOR);
    m_directoryMenu->render(m_renderTarget, hasFocus);
    m_renderTarget->render(sdl::Texture::Null, 201, 91);
    m_controlGuide->render(sdl::Texture::Null, hasFocus);
}

//                      ---- Private functions ----

bool FolderPickerState::is_root() const noexcept { return m_currentPath == PATH_ROOT; }

void FolderPickerState::load_directory(std::string_view highlight)
{
    static constexpr const char *DIR_PREFIX  = "[D] ";
    static constexpr const char *FILE_PREFIX = "[F] ";

    // A new path is made every time on purpose. Assigning a root to an existing fslib::Path doesn't clear the old one.
    const fslib::Path currentPath{m_currentPath};
    m_directory.open(currentPath);

    m_directoryMenu->reset();

    // The first option registers the folder being shown. It doubles as the display of where the picker is.
    {
        const char *registerFormat = strings::get_by_name(strings::names::FOLDERBACKUP_MENU, 2);
        std::string registerOption = stringutil::get_formatted_string(registerFormat, m_currentPath.c_str());
        m_directoryMenu->add_option(registerOption);
        m_entryOffset = 1;
    }

    // The root doesn't have a parent to go to.
    if (!FolderPickerState::is_root())
    {
        m_directoryMenu->add_option(strings::get_by_name(strings::names::FOLDERBACKUP_MENU, 3));
        m_entryOffset = 2;
    }

    if (!m_directory.is_open()) { return; }

    // Files are listed too so it's easier to tell if this is the right folder. They can't be selected.
    int index{};
    int selected = -1;
    for (const fslib::DirectoryEntry &entry : m_directory)
    {
        std::string option{entry.is_directory() ? DIR_PREFIX : FILE_PREFIX};
        option += entry.get_filename();
        m_directoryMenu->add_option(option);

        if (selected == -1 && !highlight.empty() && highlight == entry.get_filename()) { selected = index; }
        ++index;
    }

    // Start on the first entry instead of the register option so mashing A to dig through folders can't trigger it.
    if (index <= 0) { return; }
    else if (selected == -1) { selected = 0; }
    m_directoryMenu->set_selected(selected + m_entryOffset);
}

void FolderPickerState::enter_selected()
{
    const int selected = m_directoryMenu->get_selected();
    if (selected == OPTION_REGISTER)
    {
        FolderPickerState::register_current();
        return;
    }
    else if (selected == OPTION_PARENT && !FolderPickerState::is_root())
    {
        FolderPickerState::up_one_directory();
        return;
    }

    const int index = selected - m_entryOffset;
    if (!m_directory.is_open() || index < 0 || index >= m_directory.get_count()) { return; }

    const fslib::DirectoryEntry &entry = m_directory[index];
    if (!entry.is_directory()) { return; }

    std::string newPath{m_currentPath};
    if (newPath.back() != '/') { newPath += '/'; }
    newPath += entry.get_filename();
    if (newPath.length() >= SIZE_PATH_LIMIT) { return; }

    m_currentPath = std::move(newPath);
    FolderPickerState::load_directory();
}

void FolderPickerState::up_one_directory()
{
    // There's nowhere to go from the root but back.
    if (FolderPickerState::is_root())
    {
        BaseState::deactivate();
        return;
    }

    const size_t lastSlash = m_currentPath.find_last_of('/');
    if (lastSlash == m_currentPath.npos || lastSlash < PATH_ROOT.length() - 1)
    {
        BaseState::deactivate();
        return;
    }

    // This is so the cursor can be put back on the folder being left.
    const std::string leaving = m_currentPath.substr(lastSlash + 1);

    // The root keeps its slash. Nothing else does.
    if (lastSlash == PATH_ROOT.length() - 1) { m_currentPath = PATH_ROOT; }
    else { m_currentPath.erase(lastSlash); }

    FolderPickerState::load_directory(leaving);
}

void FolderPickerState::register_current()
{
    if (!config::folders::is_allowed_path(m_currentPath))
    {
        const char *popNotAllowed = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 1);
        ui::PopMessageManager::push_message(POP_TICKS, popNotAllowed);
        return;
    }
    else if (config::folders::is_registered(m_currentPath))
    {
        const char *popDuplicate = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 2);
        ui::PopMessageManager::push_message(POP_TICKS, popDuplicate);
        return;
    }

    // The name of the folder is the default.
    const size_t lastSlash        = m_currentPath.find_last_of('/');
    const std::string defaultName = lastSlash == m_currentPath.npos ? m_currentPath : m_currentPath.substr(lastSlash + 1);

    char name[SIZE_NAME_LENGTH + 1] = {0};
    const char *keyboardHeader      = strings::get_by_name(strings::names::FOLDERBACKUP_KEYBOARD, 0);
    const bool named = keyboard::get_input(SwkbdType_Normal, defaultName, keyboardHeader, name, SIZE_NAME_LENGTH);
    if (!named) { return; }

    switch (config::folders::add_folder(name, m_currentPath))
    {
        case config::folders::AddResult::Added:
        {
            const char *popFormat = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 0);
            std::string popAdded  = stringutil::get_formatted_string(popFormat, name);
            ui::PopMessageManager::push_message(POP_TICKS, popAdded);

            // That's all this state is for.
            BaseState::deactivate();
        }
        break;

        case config::folders::AddResult::Duplicate:
        {
            const char *popDuplicate = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 2);
            ui::PopMessageManager::push_message(POP_TICKS, popDuplicate);
        }
        break;

        case config::folders::AddResult::Invalid:
        {
            const char *popNotAllowed = strings::get_by_name(strings::names::FOLDERBACKUP_POPS, 1);
            ui::PopMessageManager::push_message(POP_TICKS, popNotAllowed);
        }
        break;
    }
}
