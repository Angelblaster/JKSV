#pragma once
#include "StateManager.hpp"
#include "appstates/BaseState.hpp"
#include "config/folders.hpp"
#include "fslib.hpp"
#include "remote/remote.hpp"
#include "sdl.hpp"
#include "sys/sys.hpp"
#include "ui/ui.hpp"

#include <memory>
#include <mutex>
#include <string>
#include <vector>

/// @brief This is the backup menu for a folder on the SD card. It works like BackupMenuState does for save data.
class FolderBackupState final : public BaseState
{
    public:
        /// @brief Creates a new backup menu for the folder passed.
        /// @param entry Registered folder to open the menu for.
        FolderBackupState(const config::folders::Entry &entry);

        /// @brief Creates and returns a new FolderBackupState.
        static inline std::shared_ptr<FolderBackupState> create(const config::folders::Entry &entry)
        {
            return std::make_shared<FolderBackupState>(entry);
        }

        /// @brief Creates, pushes and returns a new FolderBackupState.
        static inline std::shared_ptr<FolderBackupState> create_and_push(const config::folders::Entry &entry)
        {
            auto newState = FolderBackupState::create(entry);
            StateManager::push_state(newState);
            return newState;
        }

        /// @brief Update override.
        void update() override;

        /// @brief Render override.
        void render() override;

        /// @brief Refreshes the local and remote listings and the menu.
        void refresh();

        /// @brief Allows a task to tell this state that it wrote to the folder.
        void folder_written();

        // clang-format off
        /// @brief Types of entries in the menu.
        enum class MenuEntryType : uint8_t
        {
            Null,
            Local,
            Remote
        };

        /// @brief The menu entry. Stores the type and the index in the respective listing.
        struct MenuEntry
        {
            MenuEntryType type{};
            int index{};
        };

        /// @brief Data struct passed to tasks.
        struct DataStruct : sys::Task::DataStruct
        {
            /// @brief The folder on the SD card being backed up or restored.
            fslib::Path source{};

            /// @brief The directory the local backups of the folder are kept in.
            fslib::Path basePath{};

            /// @brief Path of the local backup being worked with. This changes according to the context.
            fslib::Path path{};

            /// @brief Name to use when the backup is uploaded.
            std::string remoteName{};

            /// @brief This is set and used when something is being targetted remotely.
            remote::Item *remoteItem{};

            /// @brief Pointer to the state so refresh() and folder_written() can be called. This can be null.
            FolderBackupState *spawningState{};

            /// @brief Whether or not the remote storage is pointing at the folder's directory and can be uploaded to.
            bool remoteReady{};
        };
        // clang-format on

        /// @brief This makes this easier to work with and type.
        using TaskData = std::shared_ptr<FolderBackupState::DataStruct>;

    private:
        /// @brief The folder this menu is for.
        config::folders::Entry m_entry{};

        /// @brief Path of the folder on the SD card.
        fslib::Path m_sourcePath{};

        /// @brief Path of the directory the folder's backups are kept in.
        fslib::Path m_directoryPath{};

        /// @brief Listing of the above.
        fslib::Directory m_directoryListing{};

        /// @brief Remote listing of the current parent.
        remote::Storage::DirectoryListing m_remoteListing{};

        /// @brief The scrolling text at the top.
        std::shared_ptr<ui::TextScroll> m_titleScroll{};

        /// @brief Whether or not the folder has anything in it to back up.
        bool m_folderHasData{};

        /// @brief Whether or not the remote storage is pointing at the folder's directory. If it isn't, the remote is left
        /// alone so backups that belong to something else can't be listed, overwritten or deleted from here.
        bool m_remoteReady{};

        /// @brief Data struct passed to tasks.
        std::shared_ptr<FolderBackupState::DataStruct> m_dataStruct{};

        /// @brief Keeps track of what the entries in the menu are.
        std::vector<FolderBackupState::MenuEntry> m_menuEntries{};

        /// @brief Pointer to the control guide string.
        const char *m_controlGuide{};

        /// @brief Width of the panel. This is set according to the control guide text.
        static inline int sm_panelWidth{};

        /// @brief The menu used by all instances.
        static inline std::shared_ptr<ui::Menu> sm_backupMenu{};

        /// @brief Prevents this and tasks calling refresh() from causing races.
        static inline std::mutex sm_menuMutex{};

        /// @brief The slide out panel used by all instances.
        static inline std::shared_ptr<ui::SlideOutPanel> sm_slidePanel{};

        /// @brief Inner render target so the menu only renders to a certain area.
        static inline sdl::SharedTexture sm_menuRenderTarget{};

        /// @brief Initializes the static members all instances share if they haven't been already.
        void initialize_static_members();

        /// @brief Creates the local backup directory if it's going to be needed.
        void ensure_target_directory();

        /// @brief Points the remote storage to the folder's directory, creating it if needed.
        void initialize_remote_storage();

        /// @brief Returns the remote storage if it's available and pointing at the folder's directory. nullptr if not.
        remote::Storage *get_remote() const noexcept;

        /// @brief Initializes the struct passed to tasks.
        void initialize_task_data();

        /// @brief Creates the string at the top of the panel.
        void initialize_info_string();

        /// @brief Called when New Backup is selected.
        void name_and_create_backup();

        /// @brief Called when a backup is selected to be overwritten.
        void confirm_overwrite();

        /// @brief Called to confirm restoring a backup.
        void confirm_restore();

        /// @brief Called to confirm deleting a backup.
        void confirm_delete();

        /// @brief Uploads the selected local backup to the remote storage.
        void upload_backup();

        /// @brief Pops the message saying there's nothing to back up.
        void pop_folder_empty();

        /// @brief Performs some cleanup and marks the state for purging.
        void deactivate_state();
};
