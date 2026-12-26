// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include <wx/aui/auibook.h>
#include <wx/choicdlg.h>
#include <wx/msgdlg.h>
#include <wx/weakref.h>

namespace edlite {

std::vector<Editor*> MainFrame::WorkspaceEditors(const wxString& scope) const
{
    std::vector<Editor*> editors;
    for (std::size_t i = 0; i < tabs_->GetPageCount(); ++i) {
        auto* editor = static_cast<FileEditor*>(tabs_->GetPage(i));
        const auto& target = editor->diskRevision.targetPath;
        if (!InsideFolder(editor->path, scope) || !InsideFolder(target, scope))
            continue;
        FileRevision current;
        wxString error;
        if (InspectFile(editor->path, current, error) && current.exists && SamePath(current.targetPath, target))
            editors.push_back(editor);
    }
    return editors;
}

void MainFrame::GoToDefinition()
{
    if (!ActiveEditor())
        return;
    const auto scope = TrustScope();
    if (!IsTrustedScope(scope)) {
        ShowApplicationStatus("Trust this folder through Tools to use Go to Definition.");
        return;
    }
    completion_.RequestDefinition(WorkspaceEditors(scope), [this, scope](DefinitionReply reply) {
        if (closing_ || !SamePath(scope, TrustScope()) || !IsTrustedScope(scope))
            return;
        if (!reply.error.empty()) {
            ShowApplicationStatus(reply.error);
        } else if (reply.locations.empty()) {
            ShowApplicationStatus("The language server found no definition.");
        } else {
            OpenDefinition(reply.locations, scope);
        }
    });
}

void MainFrame::OpenDefinition(const std::vector<CodeLocation>& locations, const wxString& scope)
{
    const wxWeakRef<FileEditor> origin(ActiveEditor());
    if (!origin.get())
        return;
    const auto revision = origin->revision;
    const auto stillCurrent = [&] {
        return !closing_ && origin.get() && ActiveEditor() == origin.get() && origin->revision == revision
            && SamePath(scope, TrustScope()) && IsTrustedScope(scope);
    };

    std::size_t selection = 0;
    if (locations.size() > 1) {
        wxArrayString choices;
        for (const auto& location : locations)
            choices.Add(location.path + wxString::Format(":%lld", 1LL + location.range.start.line));
        wxSingleChoiceDialog dialog(this, "Choose a definition to open.", "Go to Definition", choices);
        if (dialog.ShowModal() != wxID_OK || dialog.GetSelection() == wxNOT_FOUND || !stillCurrent())
            return;
        selection = static_cast<std::size_t>(dialog.GetSelection());
    }
    const auto& location = locations[selection];
    if (location.path.empty())
        return;
    if (FindOpenFile(location.path, false) == wxNOT_FOUND) {
        FileRevision resolved;
        wxString error;
        const bool local = InsideFolder(location.path, scope) && InspectFile(location.path, resolved, error)
            && InsideFolder(resolved.targetPath, scope);
        if (!local && wxMessageBox("Open this definition outside the trusted folder?\n\n" + location.path,
                                  "Go to Definition", wxYES_NO | wxNO_DEFAULT | wxICON_QUESTION, this) != wxYES)
            return;
    }
    if (!stillCurrent() || !OpenFile(location.path))
        return;
    if (auto* editor = ActiveEditor()) {
        const auto& start = location.range.start;
        if (const auto position = editor->PositionFromLsp(start))
            editor->GotoPos(*position);
        else if (start.line >= 0 && start.line < editor->GetLineCount())
            editor->GotoLine(start.line);
        editor->EnsureCaretVisible();
    }
}

}  // namespace edlite
