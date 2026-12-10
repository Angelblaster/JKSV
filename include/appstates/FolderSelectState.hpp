#pragma once
#include "StateManager.hpp"
#include "appstates/BaseState.hpp"
#include "config/folders.hpp"
#include "sdl.hpp"
#include "ui/ControlGuide.hpp"
#include "ui/Menu.hpp"

#include <cstdint>
#include <memory>
#include <vector>

/// @brief Lists the SD card folders registered for backing up. This is opened from the extras menu.
class FolderSelectState final : public BaseState
{
    public:
        /// @brief Constructor. Loads the list and builds the menu.
        FolderSelectState();

        /// @brief Creates and returns a new FolderSelectState.
        static inline std::shared_ptr<FolderSelectState> create() { return std::make_shared<FolderSelectState>(); }

        /// @brief Creates, pushes and returns a new FolderSelectState.
        static inline std::shared_ptr<FolderSelectState> create_and_push()
        {
            auto newState = FolderSelectState::create();
            StateManager::push_state(newState);
            return newState;
        }

        /// @brief Update override.
        void update() override;

        /// @brief Sub-update override. Hides the control guide.
        void sub_update() override;

        /// @brief Render override.
        void render() override;

    private:
        /// @brief Local copy of the registered folders. The menu is built from this.
        std::vector<config::folders::Entry> m_folders{};

        /// @brief Revision of the list the menu was built from.
        uint32_t m_revision{};

        /// @brief Menu of folders.
        std::shared_ptr<ui::Menu> m_folderMenu{};

        /// @brief Render target for the menu.
        sdl::SharedTexture m_renderTarget{};

        /// @brief Control guide for the bottom right corner.
        std::shared_ptr<ui::ControlGuide> m_controlGuide{};

        /// @brief Reloads the list and rebuilds the menu.
        void refresh();

        /// @brief Opens the folder picker or the backup menu depending on what's selected.
        void open_selected();

        /// @brief Confirms removing the selected folder from the list.
        void confirm_unregister();

        /// @brief Confirms backing up every folder in the list.
        void confirm_backup_all();
};
