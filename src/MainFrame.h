// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "FileEditor.h"
#include "GitGutter.h"
#include "Minimap.h"
#include "ProjectSearch.h"
#include "SessionStore.h"
#include "SpellCheck.h"

#include <chrono>
#include <optional>
#include <vector>
#include <wx/fdrepdlg.h>
#include <wx/filehistory.h>
#include <wx/frame.h>
#include <wx/timer.h>
#include <wx/treebase.h>

class wxAuiNotebook;
class wxDialog;
class wxMenu;
class wxMenuItem;
class wxSplitterWindow;
class wxTreeCtrl;

namespace edlite {

wxString AbsolutePath(const wxString& path);
wxString CanonicalFolder(const wxString& path);
bool SamePath(const wxString& first, const wxString& second);
bool InsideFolder(const wxString& path, const wxString& folder);

inline constexpr int recentItemLimit = 9;

// A history is shared by the corresponding submenu in each editor window.
class RecentPaths {
public:
    RecentPaths(wxWindowID firstCommand, const wxString& group);

    wxMenuItem* AddToMenu(wxMenu& fileMenu, const wxString& label);
    void RemoveMenu(wxMenuItem* submenu);

    wxString Get(std::size_t index) const;

    void Add(const wxString& path);

    void Remove(std::size_t index);

private:
    void Save();

    wxFileHistory history_;
    wxString group_;
    std::vector<wxMenuItem*> submenus_;
};

class MainFrame : public wxFrame {
public:
    explicit MainFrame(const Settings& settings, bool ownsRecovery = false);
    ~MainFrame() override;
    void OpenPaths(const wxArrayString& paths);
    void StartSession(bool restore);

private:
    enum {
        openFolderId = wxID_HIGHEST + 1,
        newWindowId,
        closeFolderId,
        saveAsId,
        saveAllId,
        closeTabId,
        findNextId,
        goToLineId,
        completeId,
        inspectSymbolId,
        spellCheckId,
        indentId,
        unindentId,
        wordWrapId,
        minimapId,
        trustId,
        refreshExplorerId,
        quickOpenId,
        encodingId,
        reloadId,
        languageId,
        eolLfId,
        eolCrlfId,
        eolCrId,
        definitionId,
        lineCommentId,
        blockCommentId,
        occurrenceId,
        duplicateLineId,
        moveLineUpId,
        moveLineDownId,
        gitStatusId,
        gitGutterId,
        diffSavedId,
        diffFileId,
        diffGitId,
        treeNewFileId,
        treeNewFolderId,
        treeRenameId,
        treeDeleteId,
        minimizeWindowId,
        maximizeWindowId,
        fullScreenId,
        firstRecentFileId,
        lastRecentFileId = firstRecentFileId + recentItemLimit - 1,
        firstRecentFolderId,
        lastRecentFolderId = firstRecentFolderId + recentItemLimit - 1
    };

    enum class DiffBase { Saved, File, GitIndex };

    void ConnectFolderExplorer();
    void BuildMenus();
    void BuildToolbar();
    void BindCommands();
    void ShowAbout();
    void NewWindow();
    void NewTab();
    void OpenFiles();
    void OpenFolderDialog();
    void OpenFolder(const wxString& path);
    void OpenRecentPath(std::size_t index, bool isFolder);
    void CloseFolder();
    void UpdateFolderExplorer();
    void ExpandTreeItem(const wxTreeItemId& item);
    bool OpenFile(const wxString& path, std::optional<TextEncoding> encoding = {});
    void ConnectEditor(Editor& editor);
    void ActivateTab();
    void CheckActiveFile();
    void UpdateCaption(Editor& editor);
    void UpdateCursorStatus(const Editor& editor);
    void UpdateStatus();
    void CloseActiveTab();
    void CloseTab(std::size_t index);
    bool ConfirmClose(Editor& editor);
    bool Save(Editor& editor, bool saveAs = false);
    void SaveAll();
    void ShowApplicationStatus(const wxString& message);
    void Preferences();
    void SaveAndApplySettings(const Settings& updated);
    void ApplySettings(const Settings& updated);
    void SetSpellCheck(bool enabled);
    void ChangeIndent(bool increase);
    void SetWordWrap(bool enabled);
    void SetMinimapVisible(bool visible);
    void ShowFindDialog(bool replace);
    void FindNext();
    void CloseFindDialog();
    bool SelectNextMatch(Editor& editor);
    void ReplaceMatch(Editor& editor);
    void ReplaceAllMatches(Editor& editor);
    int SearchFlags() const;
    void GoToLine();
    void OpenWithEncoding();
    void ReloadActive();
    void SetLanguage();
    void ChangeLineEndings(int mode);
    void QuickOpen();
    void ToggleTrust();
    void UpdateTrust();
    wxString TrustScope() const;
    bool IsTrustedScope(const wxString& scope) const;
    void UpdateBraceMatch(Editor& editor);
    void ShowSpellingMenu(Editor& editor, wxContextMenuEvent& event);
    void GoToDefinition();
    void OpenDefinition(const std::vector<CodeLocation>& locations, const wxString& scope);
    std::vector<Editor*> WorkspaceEditors(const wxString& scope) const;
    void RestoreSession();
    void SaveSession(bool cleanShutdown);
    void BeginShutdown(wxCloseEvent& event);
    bool ConfirmWindowClose();
    void FinishShutdown(bool canWait);
    void ExitApplication();
    FileEditor* ActiveEditor() const;
    int FindOpenFile(const wxString& path, bool resolveIdentity = true) const;
    void TreeOperation(int operation);
    void RefreshGitStatus();
    wxString GitProjectFor(const wxString& path) const;
    void UpdateGitGutter();
    void CompareActiveFile(DiffBase base);

    Settings settings_;
    Completion completion_;
    SpellCheck spell_;
    GitGutter gitGutter_;
    static RecentPaths recentFiles_;
    static RecentPaths recentFolders_;
    wxMenuItem* recentFilesMenu_ = nullptr;
    wxMenuItem* recentFoldersMenu_ = nullptr;
    wxSplitterWindow* splitter_;
    wxSplitterWindow* editorPane_;
    wxAuiNotebook* tabs_;
    Minimap* minimap_;
    wxTreeCtrl* tree_;
    ProjectGitStatus gitStatus_;
    wxString folder_;
    wxString applicationStatus_;
    const bool ownsRecovery_;
    SessionStore sessionStore_;
    wxTimer sessionTimer_{this};
    wxTimer shutdownTimer_{this};
    std::chrono::steady_clock::time_point shutdownDeadline_;
    bool sessionDirty_ = false;
    bool restoringSession_ = false;
    wxFindReplaceData findData_{wxFR_DOWN};
    wxDialog* findDialog_ = nullptr;
    bool regexSearch_ = false;
    int lastEmptyMatch_ = -1;
    unsigned long emptyMatchRevision_ = 0;
    bool wordWrap_ = false;
    bool minimapVisible_ = false;
    bool gitGutterVisible_ = true;
    bool replacing_ = false;
    bool tabClosing_ = false;
    bool closing_ = false;
};

}  // namespace edlite
