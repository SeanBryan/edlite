// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include <algorithm>
#include <utility>
#include <wx/aui/auibook.h>
#include <wx/choicdlg.h>
#include <wx/filedlg.h>
#include <wx/filefn.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/splitter.h>
#include <wx/weakref.h>

namespace edlite {

void MainFrame::NewTab()
{
    auto* editor = new FileEditor(tabs_, settings_);
    ConnectEditor(*editor);
    tabs_->AddPage(editor, "Untitled", true);
}

void MainFrame::OpenFiles()
{
    wxFileDialog dialog(this, "Open Files", folder_, {}, wxFileSelectorDefaultWildcardStr,
                        wxFD_OPEN | wxFD_FILE_MUST_EXIST | wxFD_MULTIPLE);
    if (dialog.ShowModal() == wxID_OK) {
        wxArrayString paths;
        dialog.GetPaths(paths);
        OpenPaths(paths);
    }
}

int MainFrame::FindOpenFile(const wxString& path, bool resolveIdentity) const
{
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        const auto* editor = static_cast<Editor*>(tabs_->GetPage(i));
        if (!editor->path.empty() && SamePath(editor->path, path))
            return static_cast<int>(i);
    }
    FileRevision candidate;
    wxString error;
    if (resolveIdentity && InspectFile(path, candidate, error) && candidate.exists) {
        for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
            const auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
            if (SameFileIdentity(candidate, editor->diskRevision))
                return static_cast<int>(i);
        }
    }
    return wxNOT_FOUND;
}

bool MainFrame::OpenFile(const wxString& requestedPath, std::optional<TextEncoding> encoding)
{
    const auto path = AbsolutePath(requestedPath);
    const int existing = FindOpenFile(path);
    if (existing != wxNOT_FOUND) {
        recentFiles_.Add(path);
        if (tabs_->GetSelection() != existing)
            tabs_->SetSelection(existing);
        else if (auto* editor = ActiveEditor(); editor && !editor->HasFocus())
            editor->SetFocus();
        if (!encoding)
            return true;
        auto* editor = ActiveEditor();
        if (!editor || !ConfirmClose(*editor))
            return false;
        TextFile file;
        wxString error;
        if (!ReadTextFile(path, file, error, encoding)) {
            wxMessageBox(error, "Open with Encoding", wxOK | wxICON_ERROR, this);
            return false;
        }
        completion_.Forget(*editor);
        editor->ApplyFile(std::move(file), settings_);
        ActivateTab();
        UpdateCaption(*editor);
        return true;
    }
    TextFile file;
    wxString error;
    if (!ReadTextFile(path, file, error, encoding)) {
        wxMessageBox(error + "\n\n" + path, "Open File", wxOK | wxICON_ERROR, this);
        return false;
    }
    auto* editor = new FileEditor(tabs_, settings_);
    editor->path = path;
    editor->ApplyFile(std::move(file), settings_);
    const bool replaceEmpty = !restoringSession_ && tabs_->GetPageCount() == 1 && ActiveEditor()
        && ActiveEditor()->path.empty() && !ActiveEditor()->GetModify()
        && ActiveEditor()->GetLength() == 0;
    if (replaceEmpty) {
        spell_.Forget(*ActiveEditor());
        completion_.Forget(*ActiveEditor());
        tabs_->DeletePage(0);
    }
    ConnectEditor(*editor);
    tabs_->AddPage(editor, wxFileName(path).GetFullName(), true);
    recentFiles_.Add(path);
    sessionDirty_ = true;
    return true;
}

void MainFrame::CheckActiveFile()
{
    auto* editor = ActiveEditor();
    if (restoringSession_ || !editor || editor->path.empty())
        return;
    FileRevision revision;
    wxString error;
    if (!InspectFile(editor->path, revision, error))
        applicationStatus_ = error;
    else if (revision != editor->diskRevision) {
        if (revision.exists && SamePath(revision.targetPath, editor->diskRevision.targetPath)
            && !editor->GetModify() && !editor->recovered) {
            TextFile file;
            if (ReadTextFile(editor->path, file, error, editor->encoding)) {
                const int caretLine = editor->GetCurrentLine();
                const int lineOffset = editor->GetCurrentPos() - editor->PositionFromLine(caretLine);
                const int firstVisible = editor->GetFirstVisibleLine();
                completion_.Forget(*editor);
                editor->ApplyFile(std::move(file), settings_);
                const int line = std::min(caretLine, editor->GetLineCount() - 1);
                const int caret = std::min(editor->PositionFromLine(line) + lineOffset,
                                           editor->GetLineEndPosition(line));
                editor->GotoPos(caret < editor->GetLength() ? editor->PositionBefore(editor->PositionAfter(caret)) : caret);
                editor->SetFirstVisibleLine(firstVisible);
                UpdateTrust();
                completion_.Activate(editor);
                UpdateCaption(*editor);
                applicationStatus_ = "Reloaded external changes.";
                return;
            }
        }
        applicationStatus_ = "File changed on disk. Use File → Reload from Disk to review it.";
    }
}

void MainFrame::UpdateCaption(Editor& editor)
{
    const int index = tabs_->FindPage(&editor);
    if (index == wxNOT_FOUND)
        return;
    wxString label = editor.path.empty() ? wxString("Untitled") : wxFileName(editor.path).GetFullName();
    if (editor.GetModify() || static_cast<FileEditor&>(editor).recovered)
        label += '*';
    if (tabs_->GetPageText(index) != label)
        tabs_->SetPageText(index, label);
    if (&editor == ActiveEditor())
        UpdateStatus();
}

bool MainFrame::ConfirmClose(Editor& editor)
{
    if (!editor.GetModify() && !static_cast<FileEditor&>(editor).recovered)
        return true;
    const wxString name = editor.path.empty() ? wxString("Untitled") : wxFileName(editor.path).GetFullName();
    const int answer = wxMessageBox("Save changes to " + name + "?", "edlite",
                                    wxYES_NO | wxCANCEL | wxICON_QUESTION, this);
    return answer == wxNO || (answer == wxYES && Save(editor));
}

void MainFrame::CloseActiveTab()
{
    const int page = tabs_->GetSelection();
    if (page != wxNOT_FOUND)
        CloseTab(static_cast<std::size_t>(page));
}

void MainFrame::CloseTab(std::size_t index)
{
    if (closing_ || tabClosing_ || index >= tabs_->GetPageCount())
        return;
    tabClosing_ = true;
    auto* editor = static_cast<Editor*>(tabs_->GetPage(index));
    const bool confirmed = ConfirmClose(*editor);
    if (confirmed) {
        sessionDirty_ = true;
        spell_.Forget(*editor);
        completion_.Forget(*editor);
        tabs_->DeletePage(index);
    }
    tabClosing_ = false;
    if (closing_)
        return;
    if (!confirmed) {
        if (auto* active = ActiveEditor())
            active->SetFocus();
    } else if (tabs_->GetPageCount() == 0) {
        NewTab();
    } else {
        ActivateTab();
    }
}

bool MainFrame::Save(Editor& editor, bool saveAs)
{
    auto& document = static_cast<FileEditor&>(editor);
    wxString path = editor.path;
    if (saveAs || path.empty()) {
        const wxString start = path.empty() ? folder_ : wxFileName(path).GetPath();
        wxFileDialog dialog(this, "Save File", start, wxFileName(path).GetFullName(),
                            wxFileSelectorDefaultWildcardStr, wxFD_SAVE);
        if (dialog.ShowModal() != wxID_OK)
            return false;
        path = AbsolutePath(dialog.GetPath());
    }
    const int other = FindOpenFile(path);
    if (other != wxNOT_FOUND && tabs_->GetPage(other) != &editor) {
        wxMessageBox("This file is already open in another tab.", "Save File",
                     wxOK | wxICON_ERROR, this);
        return false;
    }
    FileRevision expected;
    wxString error;
    if (!InspectFile(path, expected, error)) {
        wxMessageBox(error, "Save File", wxOK | wxICON_ERROR, this);
        return false;
    }
    if (expected.exists) {
        for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
            const auto* otherEditor = static_cast<FileEditor*>(tabs_->GetPage(i));
            const auto& otherRevision = otherEditor->diskRevision;
            if (otherEditor != &editor && otherRevision.exists
                && ((expected.identity != 0 && expected.identity == otherRevision.identity
                     && expected.volume == otherRevision.volume)
                    || SamePath(expected.targetPath, otherRevision.targetPath))) {
                wxMessageBox("This file is already open through another path.", "Save File",
                             wxOK | wxICON_ERROR, this);
                return false;
            }
        }
    }

    const bool renamed = !SamePath(path, editor.path);
    if ((!renamed && !(expected == document.diskRevision)) || (renamed && expected.exists)) {
        const wxString message = renamed ? "Replace the existing file with this buffer?"
            : "This file changed on disk since edlite read it. Overwrite the disk version?";
        if (wxMessageBox(message + "\n\n" + path, "Confirm Save", wxYES_NO | wxNO_DEFAULT
                         | wxICON_WARNING, this) != wxYES)
            return false;
    }
    FileRevision saved;
    const auto text = editor.GetTextRaw();
    if (!text.data() && editor.GetLength() != 0) {
        wxMessageBox("Could not read the editor buffer.", "Save File", wxOK | wxICON_ERROR, this);
        return false;
    }
    if (!SaveTextFile(path, std::string_view(text.data() ? text.data() : "", editor.GetLength()),
                      document.encoding, expected, saved, error)) {
        wxMessageBox(error, "Save File", wxOK | wxICON_ERROR, this);
        return false;
    }
    if (!error.empty())
        wxMessageBox(error, "Save File", wxOK | wxICON_WARNING, this);
    document.diskRevision = std::move(saved);
    document.recovered = false;
    sessionDirty_ = true;
    if (renamed) {
        completion_.Forget(editor);
        editor.path = path;
        if (!document.languageOverride)
            editor.language = DetectLanguage(path, editor.GetLine(0));
        editor.ApplyAppearance(settings_);
        document.ApplyEditingSettings(settings_);
        ActivateTab();
        spell_.TextChanged(editor);
    }
    editor.SetSavePoint();
    UpdateCaption(editor);
    completion_.Saved(editor);
    if (renamed || saveAs)
        recentFiles_.Add(path);
    if (renamed && splitter_->IsSplit())
        UpdateFolderExplorer();
    return true;
}

void MainFrame::SaveAll()
{
    std::vector<wxWeakRef<FileEditor>> dirty;
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
        if (editor->GetModify() || editor->recovered)
            dirty.emplace_back(editor);
    }
    if (dirty.empty()) {
        ShowApplicationStatus("All files are saved.");
        return;
    }
    std::size_t saved = 0;
    for (const auto& tab : dirty) {
        auto* editor = tab.get();
        if (!editor || !Save(*editor)) {
            ShowApplicationStatus(wxString::Format("Save All stopped after %zu of %zu files.", saved, dirty.size()));
            return;
        }
        ++saved;
    }
    ShowApplicationStatus(wxString::Format("Saved %zu file(s).", saved));
}

void MainFrame::OpenWithEncoding()
{
    const TextEncoding encodings[] = {TextEncoding::Utf8, TextEncoding::Utf16LE,
        TextEncoding::Utf16BE, TextEncoding::Windows1252, TextEncoding::Latin1};
    wxArrayString choices;
    for (auto encoding : encodings)
        choices.Add(EncodingName(encoding));
    wxSingleChoiceDialog choice(this, "Choose the file's existing encoding.", "Open with Encoding", choices);
    if (choice.ShowModal() != wxID_OK)
        return;
    wxFileDialog file(this, "Open File", folder_, {}, wxFileSelectorDefaultWildcardStr,
                      wxFD_OPEN | wxFD_FILE_MUST_EXIST);
    if (file.ShowModal() == wxID_OK)
        OpenFile(file.GetPath(), encodings[choice.GetSelection()]);
}

void MainFrame::ReloadActive()
{
    auto* editor = ActiveEditor();
    if (!editor || editor->path.empty())
        return;
    if ((editor->GetModify() || editor->recovered)
        && wxMessageBox("Reloading will discard unsaved buffer changes. Reload from disk?",
                        "Reload File", wxYES_NO | wxNO_DEFAULT | wxICON_WARNING, this) != wxYES)
        return;
    TextFile file;
    wxString error;
    if (!ReadTextFile(editor->path, file, error, editor->encoding)) {
        wxMessageBox(error, "Reload File", wxOK | wxICON_ERROR, this);
        return;
    }
    const int line = editor->GetCurrentLine();
    completion_.Forget(*editor);
    editor->ApplyFile(std::move(file), settings_);
    editor->GotoLine(std::min(line, editor->GetLineCount() - 1));
    ActivateTab();
    UpdateCaption(*editor);
}

void MainFrame::StartSession(bool restore)
{
    if (!ownsRecovery_ || !settings_.rememberSession)
        return;
    if (restore)
        RestoreSession();
    sessionDirty_ = true;
    sessionTimer_.Start(15000);
}

void MainFrame::SaveSession(bool cleanShutdown)
{
    if (!ownsRecovery_ || !settings_.rememberSession || restoringSession_)
        return;
    constexpr std::size_t maxRecoveryText = 32 * 1024 * 1024;
    SessionState state;
    state.folder = folder_;
    state.cleanShutdown = cleanShutdown;
    std::size_t recoveryBytes = 0;
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
        const bool modified = !cleanShutdown && (editor->GetModify() || editor->recovered);
        if (editor->path.empty() && !modified)
            continue;
        if (editor == ActiveEditor())
            state.activeTab = static_cast<int>(state.tabs.size());
        SessionTab tab;
        tab.path = editor->path;
        tab.encoding = editor->encoding;
        tab.revision = editor->diskRevision;
        tab.caret = editor->GetCurrentPos();
        tab.anchor = editor->GetAnchor();
        tab.modified = modified;
        if (modified) {
            const auto bytesNeeded = static_cast<std::size_t>(editor->GetLength());
            if (bytesNeeded > maxRecoveryText - recoveryBytes) {
                applicationStatus_ = "Open edits exceed the recovery size limit. The previous snapshot was kept.";
                sessionDirty_ = false;
                return;
            }
            if (!editor->recoveryText || editor->recoveryRevision != editor->revision) {
                const auto bytes = editor->GetTextRaw();
                if (!bytes.data() && bytesNeeded)
                    return;
                editor->recoveryText = std::make_shared<const std::string>(bytes.data() ? bytes.data() : "", bytesNeeded);
                editor->recoveryRevision = editor->revision;
            }
            tab.sharedUtf8 = editor->recoveryText;
            recoveryBytes += bytesNeeded;
        } else
            editor->recoveryText.reset();
        state.tabs.push_back(std::move(tab));
    }
    sessionStore_.QueueSave(std::move(state));
    sessionDirty_ = false;
}

void MainFrame::RestoreSession()
{
    wxString error;
    SessionState state;
    if (!sessionStore_.Load(state, error)) {
        applicationStatus_ = error;
        return;
    }
    if (state.tabs.empty() && state.folder.empty())
        return;
    const bool recovery = !state.cleanShutdown && std::any_of(state.tabs.begin(), state.tabs.end(),
        [](const auto& tab) { return tab.modified; });
    wxMessageDialog prompt(this, recovery ? "Restore the previous tabs and recovered text?"
                                          : "Reopen the tabs from the previous session?",
                           "Restore edlite Session", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION);
    prompt.SetYesNoLabels("Restore", "Discard Session");
    if (prompt.ShowModal() != wxID_YES) {
        if (!sessionStore_.Clear(error))
            applicationStatus_ = error;
        return;
    }
    restoringSession_ = true;
    if (!state.folder.empty() && wxDirExists(state.folder))
        OpenFolder(state.folder);
    wxWindow* selected = nullptr;
    if (!state.tabs.empty() && tabs_->GetPageCount() == 1 && ActiveEditor()
        && ActiveEditor()->GetLength() == 0 && ActiveEditor()->path.empty()) {
        auto* blank = ActiveEditor();
        completion_.Forget(*blank);
        spell_.Forget(*blank);
        tabs_->DeletePage(0);
    }
    for (std::size_t i = 0; i < state.tabs.size(); ++i) {
        const auto& tab = state.tabs[i];
        FileEditor* editor = nullptr;
        if (tab.modified) {
            FileRevision revision;
            wxString failure;
            const bool unchanged = !tab.path.empty() && InspectFile(tab.path, revision, failure)
                && revision.exists && revision == tab.revision;
            editor = new FileEditor(tabs_, settings_);
            if (unchanged)
                editor->path = tab.path;
            editor->ApplyFile({tab.utf8, tab.encoding, unchanged ? revision : FileRevision{}}, settings_);
            editor->recovered = true;
            ConnectEditor(*editor);
            const wxString caption = tab.path.empty() ? wxString("Recovered")
                : unchanged ? wxFileName(tab.path).GetFullName()
                            : "Recovered " + wxFileName(tab.path).GetFullName();
            tabs_->AddPage(editor, caption + "*", true);
        } else if (!tab.path.empty() && wxFileExists(tab.path) && OpenFile(tab.path, tab.encoding)) {
            editor = ActiveEditor();
        }
        if (editor) {
            editor->SetAnchor(std::clamp(tab.anchor, 0, editor->GetLength()));
            editor->SetCurrentPos(std::clamp(tab.caret, 0, editor->GetLength()));
            editor->EnsureCaretVisible();
            if (static_cast<int>(i) == state.activeTab)
                selected = editor;
        }
    }
    if (selected)
        tabs_->SetSelection(tabs_->FindPage(selected));
    if (tabs_->GetPageCount() == 0)
        NewTab();
    restoringSession_ = false;
    ActivateTab();
}

}  // namespace edlite
