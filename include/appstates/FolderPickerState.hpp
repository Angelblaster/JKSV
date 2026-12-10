#pragma once
#include "StateManager.hpp"
#include "appstates/BaseState.hpp"
#include "fslib.hpp"
#include "sdl.hpp"
#include "ui/ControlGuide.hpp"
#include "ui/Menu.hpp"

#include <memory>
#include <string>
#include <string_view>

/// @brief Simple SD card browser used to pick the folder to register for backing up.
class FolderPickerState final : public BaseState
{
    public:
        /// @brief Constructor. Starts at the root of the SD card.
        FolderPickerState();

        /// @brief Creates and returns a new FolderPickerState.
        static inline std::shared_ptr<FolderPickerState> create() { return std::make_shared<FolderPickerState>(); }

        /// @brief Creates, pushes and returns a new FolderPickerState.
        static inline std::shared_ptr<FolderPickerState> create_and_push()
        {
            auto newState = FolderPickerState::create();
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
        /// @brief The folder currently being shown. This is kept as a string and turned into a path when it's needed.
        std::string m_currentPath{};

        /// @brief Listing of the current folder.
        fslib::Directory m_directory{};

        /// @brief Number of options in the menu that come before the listing.
        int m_entryOffset{};

        /// @brief Menu showing the current folder.
        std::shared_ptr<ui::Menu> m_directoryMenu{};

        /// @brief Render target for the menu.
        sdl::SharedTexture m_renderTarget{};

        /// @brief Control guide for the bottom right corner.
        std::shared_ptr<ui::ControlGuide> m_controlGuide{};

        /// @brief Returns whether or not the current folder is the root of the SD card.
        bool is_root() const noexcept;

        /// @brief Reads the current folder and rebuilds the menu.
        /// @param highlight Optional. Name of the entry to put the cursor on.
        void load_directory(std::string_view highlight = {});

        /// @brief Handles A being pressed on the selected option.
        void enter_selected();

        /// @brief Goes up one folder. Closes the picker if there's nowhere left to go.
        void up_one_directory();

        /// @brief Asks for a name and registers the current folder.
        void register_current();
};
