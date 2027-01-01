// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include "BackgroundTask.h"

#include <algorithm>
#include <utility>
#include <wx/aui/auibook.h>
#include <wx/dialog.h>
#include <wx/dir.h>
#include <wx/dirdlg.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/listbox.h>
#include <wx/menu.h>
#include <wx/msgdlg.h>
#include <wx/sizer.h>
#include <wx/splitter.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/treectrl.h>
#include <wx/wupdlock.h>

#include <map>

#ifdef _WIN32
#include <iterator>
#include <wx/msw/wrapwin.h>
#include <winternl.h>
#else
#include <cstdio>
#include <filesystem>
#include <fcntl.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/fs.h>
#include <sys/syscall.h>
#endif
#endif

namespace edlite {

namespace {

int FileImageIndex(const wxString& path)
{
    static const wxString sourceExtensions =
        ";c;cc;cpp;cxx;h;hh;hpp;hxx;m;mm;cs;fs;java;kt;kts;py;pyw;js;jsx;mjs;cjs;ts;tsx;go;rs;rb;php;"
        "pl;pm;sh;bash;zsh;fish;ps1;bat;cmd;sql;lua;r;swift;v;vhd;vhdl;sv;";
    static std::map<wxString, int> cache;
    const wxString extension = wxFileName(path).GetExt().Lower();
    const auto found = cache.find(extension);
    if (found != cache.end())
        return found->second;
    const int image = sourceExtensions.Find(";" + extension + ";") != wxNOT_FOUND ? 2 : 1;
    return cache.emplace(extension, image).first->second;
}

class TreePath : public wxTreeItemData {
public:
    TreePath(const wxString& filename, bool directory) : path(filename), isDirectory(directory) {}
    wxString path;
    bool isDirectory;
};

// An empty new name means delete. Both operations use the verified object or directory handle.
bool ChangeTreeEntry(const wxString& path, bool directory, const wxString& newName = {})
{
#ifdef _WIN32
    const auto name = newName.ToStdWstring();
    auto expected = path.ToStdWstring();
    std::replace(expected.begin(), expected.end(), L'/', L'\\');
    if (expected.compare(0, 4, L"\\\\?\\") != 0)
        expected = expected.compare(0, 2, L"\\\\") == 0 ? L"\\\\?\\UNC\\" + expected.substr(2) : L"\\\\?\\" + expected;
    std::wstring resolved(expected.size() + 1, L'\0');
    const HANDLE entry = CreateFileW(expected.c_str(), DELETE | FILE_READ_ATTRIBUTES,
        FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
        FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (entry == INVALID_HANDLE_VALUE)
        return false;
    FILE_ATTRIBUTE_TAG_INFO attributes{};
    bool changed = false;
    if (GetFinalPathNameByHandleW(entry, resolved.data(), static_cast<DWORD>(resolved.size()), FILE_NAME_NORMALIZED)
            == expected.size() && resolved.compare(0, expected.size(), expected) == 0
        && GetFileInformationByHandleEx(entry, FileAttributeTagInfo, &attributes, sizeof(attributes))
        && ((attributes.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0) == directory
        && (!directory || !(attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))) {
        if (newName.empty()) {
            FILE_DISPOSITION_INFO remove{TRUE};
            changed = SetFileInformationByHandle(entry, FileDispositionInfo, &remove, sizeof(remove));
        } else {
            // The native rename with a single name and a null root stays in the source directory.
            struct {
                DWORD flags;
                HANDLE root;
                DWORD nameBytes;
                wchar_t name[256];
            } rename{};
            // The SDK's user-mode headers can omit the full FILE_INFORMATION_CLASS enum.
            constexpr int fileRenameInformation = 10;
            using SetInformation = NTSTATUS (NTAPI *)(HANDLE, PIO_STATUS_BLOCK, PVOID, ULONG, int);
            const auto address = reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"),
                                                                        "NtSetInformationFile"));
            const auto set = reinterpret_cast<SetInformation>(address);
            IO_STATUS_BLOCK status{};
            if (set && name.size() < std::size(rename.name)) {
                rename.nameBytes = static_cast<DWORD>(name.size() * sizeof(wchar_t));
                std::copy(name.begin(), name.end(), rename.name);
                changed = set(entry, &status, &rename, sizeof(rename), fileRenameInformation) >= 0;
            }
        }
    }
    return CloseHandle(entry) && changed;
#else
    const auto utf8 = path.utf8_str();
    if (!utf8.data())
        return false;
    const auto source = std::filesystem::u8path(utf8.data());
    const auto leaf = source.filename();
    const auto components = source.parent_path().relative_path();
    const auto name = newName.utf8_str();
    constexpr int flags = O_RDONLY | O_DIRECTORY | O_NOFOLLOW | O_CLOEXEC;
    int parent = open(source.root_path().c_str(), flags);
    // Walk each component without following links, then use only leaf names.
    for (const auto& component : components) {
        if (parent < 0)
            return false;
        const int child = openat(parent, component.c_str(), flags);
        close(parent);
        parent = child;
    }
    if (parent < 0)
        return false;
    bool changed = false;
    if (newName.empty()) {
        changed = unlinkat(parent, leaf.c_str(), directory ? AT_REMOVEDIR : 0) == 0;
    } else if (name.data()) {
#if defined(__linux__) && defined(SYS_renameat2)
        changed = syscall(SYS_renameat2, parent, leaf.c_str(), parent, name.data(), RENAME_NOREPLACE) == 0;
#elif defined(__APPLE__) && defined(RENAME_EXCL)
        changed = renameatx_np(parent, leaf.c_str(), parent, name.data(), RENAME_EXCL) == 0;
#endif
    }
    close(parent);
    return changed;
#endif
}

}  // namespace

void MainFrame::ConnectFolderExplorer()
{
    tree_->Bind(wxEVT_TREE_ITEM_EXPANDING, [this](wxTreeEvent& event) {
        ExpandTreeItem(event.GetItem());
        event.Skip();
    });
    tree_->Bind(wxEVT_TREE_ITEM_ACTIVATED, [this](wxTreeEvent& event) {
        const auto* data = static_cast<TreePath*>(tree_->GetItemData(event.GetItem()));
        if (data && !data->isDirectory)
            OpenFile(data->path);
        else if (data)
            tree_->Toggle(event.GetItem());
    });
    tree_->Bind(wxEVT_TREE_ITEM_MENU, [this](wxTreeEvent& event) {
        if (!closing_) {
            tree_->SelectItem(event.GetItem());
            wxMenu menu;
            menu.Append(treeNewFileId, "New File...");
            menu.Append(treeNewFolderId, "New Folder...");
            menu.Append(treeRenameId, "Rename...");
            menu.Append(treeDeleteId, "Delete...");
            menu.AppendSeparator();
            menu.Append(refreshExplorerId, "Refresh Folder Explorer");
            menu.Append(gitStatusId, "Refresh Git Indicators");
            PopupMenu(&menu);
        }
    });
}

void MainFrame::OpenFolderDialog()
{
    wxDirDialog dialog(this, "Open Folder", folder_, wxDD_DIR_MUST_EXIST);
    if (dialog.ShowModal() == wxID_OK)
        OpenFolder(dialog.GetPath());
}

void MainFrame::OpenRecentPath(std::size_t index, bool isFolder)
{
    auto& history = isFolder ? recentFolders_ : recentFiles_;
    const wxString path = history.Get(index);
    if (path.empty())
        return;

    if (!(isFolder ? wxDirExists(path) : wxFileExists(path))) {
        history.Remove(index);
        wxMessageBox("This location is no longer available.\n\n" + path,
                     isFolder ? "Recent Folders" : "Recent Files", wxOK | wxICON_INFORMATION, this);
        return;
    }

    if (isFolder)
        OpenFolder(path);
    else
        OpenFile(path);
}

void MainFrame::OpenPaths(const wxArrayString& paths)
{
    if (closing_)
        return;
    for (const auto& path : paths) {
        if (wxDirExists(path))
            OpenFolder(path);
    }
    for (const auto& path : paths) {
        if (!wxDirExists(path))
            OpenFile(path);
    }
}

void MainFrame::OpenFolder(const wxString& path)
{
    const wxString absolutePath = CanonicalFolder(path);
    if (absolutePath.empty())
        return;
    if (SamePath(absolutePath, folder_)) {
        recentFolders_.Add(absolutePath);
        return;
    }
    folder_ = absolutePath;
    gitStatus_ = {};
    completion_.SetWorkspaceTrusted(false);
    if (!splitter_->IsSplit())
        splitter_->SplitVertically(tree_, editorPane_, FromDIP(220));
    UpdateFolderExplorer();
    completion_.SetProject(folder_);
    UpdateTrust();
    UpdateGitGutter();
    completion_.RetryUnavailableServers();
    recentFolders_.Add(folder_);
    sessionDirty_ = true;
    UpdateStatus();
}

void MainFrame::CloseFolder()
{
    folder_.clear();
    gitStatus_ = {};
    completion_.SetWorkspaceTrusted(false);
    if (splitter_->IsSplit())
        splitter_->Unsplit(tree_);
    tree_->DeleteAllItems();
    completion_.SetProject({});
    UpdateTrust();
    UpdateGitGutter();
    completion_.RetryUnavailableServers();
    sessionDirty_ = true;
    UpdateStatus();
}

void MainFrame::UpdateFolderExplorer()
{
    const wxWindowUpdateLocker update(tree_);
    std::vector<wxString> expanded;
    wxString selected;
    if (tree_->GetSelection().IsOk()) {
        if (const auto* data = static_cast<TreePath*>(tree_->GetItemData(tree_->GetSelection())))
            selected = data->path;
    }
    const auto remember = [&](const auto& self, const wxTreeItemId& item) -> void {
        if (!item.IsOk() || !tree_->IsExpanded(item))
            return;
        if (const auto* data = static_cast<TreePath*>(tree_->GetItemData(item)))
            expanded.push_back(data->path);
        wxTreeItemIdValue cookie;
        for (auto child = tree_->GetFirstChild(item, cookie); child.IsOk();
             child = tree_->GetNextChild(item, cookie))
            self(self, child);
    };
    remember(remember, tree_->GetRootItem());
    tree_->DeleteAllItems();
    if (folder_.empty())
        return;
    const auto root = tree_->AddRoot(folder_, 0, -1, new TreePath(folder_, true));
    tree_->SetItemHasChildren(root);
    tree_->Expand(root);
    const auto restore = [&](const auto& self, const wxTreeItemId& item) -> void {
        const auto* data = static_cast<TreePath*>(tree_->GetItemData(item));
        if (data && SamePath(data->path, selected))
            tree_->SelectItem(item);
        if (item != root && (!data || std::find(expanded.begin(), expanded.end(), data->path) == expanded.end()))
            return;
        tree_->Expand(item);
        wxTreeItemIdValue cookie;
        for (auto child = tree_->GetFirstChild(item, cookie); child.IsOk();
             child = tree_->GetNextChild(item, cookie))
            self(self, child);
    };
    restore(restore, root);
}

void MainFrame::ExpandTreeItem(const wxTreeItemId& item)
{
    if (tree_->GetChildrenCount(item, false) != 0)
        return;
    const auto* data = static_cast<TreePath*>(tree_->GetItemData(item));
    if (!data || !data->isDirectory)
        return;

    wxDir directory(data->path);
    if (!directory.IsOpened()) {
        tree_->SetItemHasChildren(item, false);
        return;
    }
    const wxWindowUpdateLocker update(tree_);
    for (const int kind : {wxDIR_DIRS, wxDIR_FILES}) {
        wxArrayString entries;
        wxString name;
        for (bool found = directory.GetFirst(&name, {}, kind | wxDIR_HIDDEN); found; found = directory.GetNext(&name))
            entries.Add(name);
        entries.Sort();
        const bool isDirectory = kind == wxDIR_DIRS;
        for (const auto& entry : entries) {
            const wxString path = wxFileName(data->path, entry).GetFullPath();
            const auto status = gitStatus_.labels.find(path);
            const auto label = status == gitStatus_.labels.end() ? entry : entry + "  [" + status->second + "]";
            const auto child = tree_->AppendItem(item, label, isDirectory ? 0 : FileImageIndex(path), -1,
                                                new TreePath(path, isDirectory));
            if (isDirectory)
                tree_->SetItemHasChildren(child);
        }
    }
    if (tree_->GetChildrenCount(item, false) == 0)
        tree_->SetItemHasChildren(item, false);
}

wxString MainFrame::TrustScope() const
{
    const auto* editor = ActiveEditor();
    if (!editor || editor->path.empty())
        return folder_;
    const wxString& target = editor->diskRevision.targetPath;
    const wxString directory = wxFileName(editor->path).GetPath();
    const wxString resolved = wxFileName(target).GetPath();
    if (InsideFolder(editor->path, folder_) && InsideFolder(target, folder_))
        return folder_;
    // An alternate path can make a server resolve a different configuration.
    return !target.empty() && SamePath(directory, resolved) ? directory : wxString();
}

bool MainFrame::IsTrustedScope(const wxString& scope) const
{
    return TrustedFolderIndex(settings_.trustedFolders, scope) != wxNOT_FOUND;
}

void MainFrame::UpdateTrust()
{
    const wxString scope = TrustScope();
    bool trusted = IsTrustedScope(scope) && SamePath(scope, CanonicalTrustDirectory(scope));
    if (const auto* editor = ActiveEditor(); trusted && editor && !editor->path.empty()) {
        FileRevision current;
        wxString error;
        trusted = InspectFile(editor->path, current, error) && current.exists
            && SamePath(current.targetPath, editor->diskRevision.targetPath);
        if (!trusted)
            applicationStatus_ = "File location changed on disk. Reload it to re-enable code intelligence.";
    }
    completion_.SetWorkspaceTrusted(trusted);
}

void MainFrame::ToggleTrust()
{
    const wxString scope = TrustScope();
    if (scope.empty())
        return;

    const int existing = TrustedFolderIndex(settings_.trustedFolders, scope);
    if (existing != wxNOT_FOUND) {
        Settings updated = settings_;
        updated.trustedFolders.RemoveAt(static_cast<std::size_t>(existing));
        SaveAndApplySettings(updated);
        return;
    }

    if (!SamePath(scope, CanonicalTrustDirectory(scope))) {
        ShowApplicationStatus("Open the folder's current location to approve it for code intelligence.");
        return;
    }
    const wxString message = "Save trust for this folder, including future launches?\n\n"
        + scope + "\n\nLanguage servers can read project configuration and dependencies and run tools "
                  "with your account's permissions. Manage approvals in Settings > Trusted Folders.";
    if (wxMessageBox(message, "Trust Folder", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES
        || closing_ || !SamePath(scope, TrustScope()) || !SamePath(scope, CanonicalTrustDirectory(scope))
        || IsTrustedScope(scope))
        return;
    if (settings_.trustedFolders.size() >= Settings::maxTrustedFolders) {
        ShowApplicationStatus("Remove an entry in Settings > Trusted Folders before adding another.");
        return;
    }
    Settings updated = settings_;
    updated.trustedFolders.Add(scope);
    SaveAndApplySettings(updated);
}

void MainFrame::QuickOpen()
{
    if (folder_.empty()) {
        wxMessageBox("Open a folder first.", "Quick Open", wxOK | wxICON_INFORMATION, this);
        return;
    }
    const auto root = folder_;
    const auto data = RunBackgroundTask(this, "Quick Open", "Reading the project folder…", [&](const auto& cancel) {
        return ListProjectFiles(root, cancel);
    });
    if (!data || closing_ || !SamePath(root, folder_))
        return;
    if (!data->error.empty()) {
        ShowApplicationStatus(data->error);
        return;
    }
    const auto& files = data->matches;
    std::vector<wxString> foldedNames;
    foldedNames.reserve(files.size());
    for (const auto& file : files)
        foldedNames.push_back(file.label.Lower());

    wxDialog dialog(this, wxID_ANY, "Quick Open", wxDefaultPosition, FromDIP(wxSize(620, 440)),
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    dialog.SetSizer(layout);
    auto* field = new wxTextCtrl(&dialog, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize, wxTE_PROCESS_ENTER);
    field->SetHint("Filter relative paths");
    auto* list = new wxListBox(&dialog, wxID_ANY);
    layout->Add(field, 0, wxEXPAND | wxALL, 8);
    layout->Add(list, 1, wxEXPAND | wxLEFT | wxRIGHT, 8);
    layout->Add(dialog.CreateStdDialogButtonSizer(wxOK | wxCANCEL), 0, wxEXPAND | wxALL, 8);
    std::vector<std::size_t> indexes;
    const auto filter = [&] {
        const auto query = field->GetValue().Lower();
        wxArrayString visible;
        indexes.clear();
        for (std::size_t i = 0; i < files.size(); ++i) {
            if (foldedNames[i].find(query) == wxString::npos)
                continue;
            indexes.push_back(i);
            visible.Add(files[i].label);
            if (indexes.size() == 600)
                break;
        }
        list->Set(visible);
        if (!indexes.empty())
            list->SetSelection(0);
    };
    filter();
    field->Bind(wxEVT_TEXT, [&](wxCommandEvent&) { filter(); });
    field->Bind(wxEVT_TEXT_ENTER, [&](wxCommandEvent&) {
        if (list->GetSelection() != wxNOT_FOUND)
            dialog.EndModal(wxID_OK);
    });
    list->Bind(wxEVT_LISTBOX_DCLICK, [&](wxCommandEvent&) { dialog.EndModal(wxID_OK); });
    dialog.CentreOnParent();
    field->SetFocus();
    if (dialog.ShowModal() == wxID_OK && list->GetSelection() != wxNOT_FOUND
        && !closing_ && SamePath(root, folder_))
        OpenFile(files[indexes[list->GetSelection()]].path);
}

void MainFrame::RefreshGitStatus()
{
    gitGutter_.Refresh();
    if (folder_.empty())
        return;
    const auto root = folder_;
    auto status = RunBackgroundTask(this, "Git Indicators", "Reading the project folder…", [&](const auto& cancel) {
        return ReadProjectGitStatus(root, cancel);
    });
    if (!status)
        return;
    gitStatus_ = std::move(*status);
    UpdateFolderExplorer();
    if (!gitStatus_.error.empty())
        applicationStatus_ = gitStatus_.error;
    else if (gitStatus_.limited)
        applicationStatus_ = "Git indicators reached the scan limit.";
    else if (!gitStatus_.available)
        applicationStatus_ = "No supported local Git index in this folder.";
    else
        applicationStatus_ = "Git indicators refreshed.";
}

void MainFrame::UpdateGitGutter()
{
    auto* editor = ActiveEditor();
    if (!gitGutterVisible_ || !editor || editor->path.empty()) {
        gitGutter_.Show(nullptr, {});
        return;
    }
    gitGutter_.Show(editor, GitProjectFor(editor->path));
}

wxString MainFrame::GitProjectFor(const wxString& path) const
{
    return InsideFolder(path, folder_) ? folder_ : wxFileName(path).GetPath();
}

void MainFrame::TreeOperation(int operation)
{
    const auto selection = tree_->GetSelection();
    if (folder_.empty() || !selection.IsOk())
        return;
    const auto* item = static_cast<TreePath*>(tree_->GetItemData(selection));
    if (!item)
        return;
    const wxString root = folder_;
    const wxString path = item->path;
    const bool isDirectory = item->isDirectory;
    const bool creating = operation == treeNewFileId || operation == treeNewFolderId;
    const wxString parent = isDirectory && creating ? path : wxFileName(path).GetPath();
    const auto canonical = CanonicalFolder(parent);
    if (canonical.empty() || (!SamePath(canonical, folder_)
        && !InsideFolder(wxFileName(canonical, "entry").GetFullPath(), folder_)))
        return;
    if (!creating && (SamePath(path, folder_) || !InsideFolder(path, folder_)
        || (isDirectory && !SamePath(CanonicalFolder(path), path))))
        return;
    if (!creating) {
        for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
            const auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
            if (SamePath(editor->path, path) || (isDirectory && InsideFolder(editor->path, path))
                || (isDirectory && InsideFolder(editor->diskRevision.targetPath, path))) {
                wxMessageBox("Close the affected tabs before changing this path.", "Folder Explorer",
                             wxOK | wxICON_INFORMATION, this);
                return;
            }
        }
        if (!isDirectory && FindOpenFile(path) != wxNOT_FOUND) {
            wxMessageBox("Close the file tab before changing this path.", "Folder Explorer",
                         wxOK | wxICON_INFORMATION, this);
            return;
        }
    }
    if (operation == treeDeleteId) {
        if (wxMessageBox("Permanently delete this file or empty folder?\n\n" + path, "Confirm Delete",
                         wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES
            || closing_ || !SamePath(root, folder_))
            return;
        if (!ChangeTreeEntry(path, isDirectory))
            wxMessageBox("Delete failed. Folders must be empty.", "Folder Explorer", wxOK | wxICON_ERROR, this);
        UpdateFolderExplorer();
        return;
    }
    const wxString title = operation == treeRenameId ? "Rename Project Entry"
        : operation == treeNewFolderId ? "New Folder" : "New File";
    wxTextEntryDialog dialog(this, "Name in " + canonical, title,
                             operation == treeRenameId ? wxFileName(path).GetFullName() : wxString());
    if (dialog.ShowModal() != wxID_OK || closing_ || !SamePath(root, folder_))
        return;
    auto name = dialog.GetValue();
    name.Trim().Trim(false);
    if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\:") != wxString::npos) {
        wxMessageBox("Enter a single file or folder name.", title, wxOK | wxICON_WARNING, this);
        return;
    }
    const auto destination = wxFileName(canonical, name).GetFullPath();
    if (SamePath(destination, path))
        return;
    bool done = false;
    wxString error;
    if (operation == treeRenameId) {
        done = ChangeTreeEntry(path, isDirectory, name);
    } else if (operation == treeNewFolderId) {
        done = wxFileName::Mkdir(destination);
    } else {
        FileRevision revision, saved;
        done = InspectFile(destination, revision, error) && !revision.exists
            && SaveTextFile(destination, "", TextEncoding::Utf8, revision, saved, error);
        if (done)
            OpenFile(destination);
    }
    if (!done)
        wxMessageBox(error.empty() ? wxString("The project entry could not be changed.") : error,
                     title, wxOK | wxICON_ERROR, this);
    UpdateFolderExplorer();
}

}  // namespace edlite
