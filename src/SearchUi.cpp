// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include "EditorTools.h"

#include <utility>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/dialog.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/textctrl.h>
#include <wx/textdlg.h>
#include <wx/utils.h>

namespace edlite {

void MainFrame::ShowFindDialog(bool replace)
{
    auto* editor = ActiveEditor();
    if (!editor)
        return;
    if (findDialog_ && replacing_ == replace) {
        findDialog_->Raise();
        return;
    }
    CloseFindDialog();
    const wxString selection = editor->GetSelectedText();
    if (!selection.empty())
        findData_.SetFindString(selection);
    lastEmptyMatch_ = -1;
    replacing_ = replace;
    auto* dialog = new wxDialog(this, wxID_ANY, replace ? "Replace" : "Find", wxDefaultPosition,
                                FromDIP(wxSize(500, replace ? 320 : 240)),
                                wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    findDialog_ = dialog;
    auto* layout = new wxBoxSizer(wxVERTICAL);
    dialog->SetSizer(layout);
    auto* find = new wxTextCtrl(dialog, wxID_ANY, findData_.GetFindString(),
                                wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE);
    find->SetName("Find");
    layout->Add(new wxStaticText(dialog, wxID_ANY, "Find"), 0, wxLEFT | wxTOP, 8);
    layout->Add(find, 1, wxEXPAND | wxALL, 8);
    wxTextCtrl* replacement = nullptr;
    if (replace) {
        replacement = new wxTextCtrl(dialog, wxID_ANY, findData_.GetReplaceString(),
                                      wxDefaultPosition, wxDefaultSize, wxTE_MULTILINE);
        replacement->SetName("Replace with");
        layout->Add(new wxStaticText(dialog, wxID_ANY, "Replace with"), 0, wxLEFT, 8);
        layout->Add(replacement, 1, wxEXPAND | wxALL, 8);
    }
    auto* options = new wxBoxSizer(wxHORIZONTAL);
    layout->Add(options, 0, wxEXPAND | wxLEFT | wxRIGHT, 8);
    auto* matchCase = new wxCheckBox(dialog, wxID_ANY, "Match case");
    auto* wholeWord = new wxCheckBox(dialog, wxID_ANY, "Whole word");
    auto* regex = new wxCheckBox(dialog, wxID_ANY, "Regular expression");
    matchCase->SetValue(findData_.GetFlags() & wxFR_MATCHCASE);
    wholeWord->SetValue(findData_.GetFlags() & wxFR_WHOLEWORD);
    regex->SetValue(regexSearch_);
    for (auto* option : {matchCase, wholeWord, regex})
        options->Add(option, 0, wxRIGHT, 8);
    auto* buttons = new wxBoxSizer(wxHORIZONTAL);
    layout->Add(buttons, 0, wxALL | wxALIGN_RIGHT, 8);
    const auto read = [=](bool down) {
        if (findData_.GetFindString() != find->GetValue() || regexSearch_ != regex->GetValue())
            lastEmptyMatch_ = -1;
        findData_.SetFindString(find->GetValue());
        findData_.SetFlags((down ? wxFR_DOWN : 0) | (matchCase->GetValue() ? wxFR_MATCHCASE : 0)
                          | (wholeWord->GetValue() ? wxFR_WHOLEWORD : 0));
        if (replacement)
            findData_.SetReplaceString(replacement->GetValue());
        regexSearch_ = regex->GetValue();
    };
    const auto add = [dialog, buttons](const wxString& label, auto action) {
        auto* button = new wxButton(dialog, wxID_ANY, label);
        buttons->Add(button, 0, wxLEFT, 4);
        button->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
    };
    const auto findInDirection = [this, read](bool down) {
        read(down);
        if (auto* current = ActiveEditor(); current && !SelectNextMatch(*current))
            wxBell();
    };
    add("Previous", [findInDirection] { findInDirection(false); });
    add("Next", [findInDirection] { findInDirection(true); });
    if (replace) {
        add("Replace", [this, read] {
            read(findData_.GetFlags() & wxFR_DOWN);
            if (auto* current = ActiveEditor())
                ReplaceMatch(*current);
        });
        add("Replace All", [this, read] {
            read(true);
            if (auto* current = ActiveEditor())
                ReplaceAllMatches(*current);
        });
    }
    auto* close = new wxButton(dialog, wxID_CANCEL, "Close");
    buttons->Add(close, 0, wxLEFT, 4);
    close->Bind(wxEVT_BUTTON, [this](wxCommandEvent&) { CloseFindDialog(); });
    dialog->Bind(wxEVT_CHAR_HOOK, [this, findInDirection, find, replacement](wxKeyEvent& event) {
        const int key = event.GetKeyCode();
        if (key == WXK_ESCAPE) {
            CloseFindDialog();
            return;
        }
        if ((key == WXK_RETURN || key == WXK_NUMPAD_ENTER) && !event.ShiftDown()
            && (find->HasFocus() || (replacement && replacement->HasFocus()))) {
            findInDirection(findData_.GetFlags() & wxFR_DOWN);
            return;
        }
        event.Skip();
    });
    dialog->Bind(wxEVT_CLOSE_WINDOW, [this](wxCloseEvent&) { CloseFindDialog(); });
    dialog->SetMinSize(dialog->FromDIP(wxSize(460, 220)));
    dialog->CentreOnParent();
    dialog->Show();
    find->SelectAll();
    find->SetFocus();
}

void MainFrame::CloseFindDialog()
{
    if (auto* dialog = std::exchange(findDialog_, nullptr)) {
        dialog->Hide();
        dialog->Destroy();
        if (!closing_) {
            if (auto* editor = ActiveEditor())
                editor->SetFocus();
        }
    }
}

void MainFrame::FindNext()
{
    if (auto* editor = ActiveEditor()) {
        if (findData_.GetFindString().empty()) {
            ShowFindDialog(false);
            return;
        }
        if (!SelectNextMatch(*editor))
            wxBell();
        editor->SetFocus();
    }
}

int MainFrame::SearchFlags() const
{
    const int flags = findData_.GetFlags();
    return (flags & wxFR_MATCHCASE ? wxSTC_FIND_MATCHCASE : 0)
        | (flags & wxFR_WHOLEWORD ? wxSTC_FIND_WHOLEWORD : 0);
}

static wxString SearchNewlines(wxString text, const Editor& editor)
{
    text.Replace("\r\n", "\n");
    text.Replace("\r", "\n");
    if (editor.GetEOLMode() == wxSTC_EOL_CRLF)
        text.Replace("\n", "\r\n");
    else if (editor.GetEOLMode() == wxSTC_EOL_CR)
        text.Replace("\n", "\r");
    return text;
}

bool MainFrame::SelectNextMatch(Editor& editor)
{
    wxString term = findData_.GetFindString();
    if (term.empty())
        return false;
    applicationStatus_.clear();
    if (!regexSearch_)
        term = SearchNewlines(std::move(term), editor);
    const bool forward = findData_.GetFlags() & wxFR_DOWN;
    const int length = editor.GetLength();
    int position = forward ? editor.GetSelectionEnd() : editor.GetSelectionStart();
    const bool repeatEmpty = editor.GetSelectionEmpty() && position == lastEmptyMatch_
        && emptyMatchRevision_ == editor.revision;
    if (repeatEmpty)
        position = forward ? (position < length ? editor.PositionAfter(position) : 0)
                           : (position > 0 ? editor.PositionBefore(position) : length);
    if (regexSearch_) {
        wxString error;
        const auto next = FindRegexStep(editor, term, SearchFlags(), position, forward, error);
        if (!error.empty())
            ShowApplicationStatus(error);
        if (!next)
            return false;
        editor.SetSelection(next->start, next->end);
        editor.EnsureCaretVisible();
        lastEmptyMatch_ = next->start == next->end ? next->start : -1;
        emptyMatchRevision_ = editor.revision;
        return true;
    }
    editor.SetSearchFlags(SearchFlags());
    editor.SetTargetRange(position, forward ? length : 0);
    if (editor.SearchInTarget(term) < 0) {
        editor.SetTargetRange(forward ? 0 : length, position);
        if (editor.SearchInTarget(term) < 0)
            return false;
    }
    const int start = editor.GetTargetStart();
    const int end = editor.GetTargetEnd();
    editor.SetSelection(start, end);
    editor.EnsureCaretVisible();
    lastEmptyMatch_ = start == end ? start : -1;
    emptyMatchRevision_ = editor.revision;
    return true;
}

void MainFrame::ReplaceMatch(Editor& editor)
{
    wxString term = findData_.GetFindString();
    if (editor.GetReadOnly() || term.empty())
        return;
    applicationStatus_.clear();
    if (!regexSearch_)
        term = SearchNewlines(std::move(term), editor);
    const int start = editor.GetSelectionStart();
    const int end = editor.GetSelectionEnd();
    auto replacement = SearchNewlines(findData_.GetReplaceString(), editor);
    if (regexSearch_) {
        wxString error;
        const auto hit = FindRegexSelection(editor, term, SearchFlags(), start, end, replacement, error);
        if (!error.empty()) {
            ShowApplicationStatus(error);
            return;
        }
        if (!hit) {
            if (!SelectNextMatch(editor))
                wxBell();
            return;
        }
        replacement = hit->replacement;
        editor.SetTargetRange(start, end);
    } else {
        editor.SetSearchFlags(SearchFlags());
        editor.SetTargetRange(start, end);
        if (editor.SearchInTarget(term) != start || editor.GetTargetEnd() != end) {
            if (!SelectNextMatch(editor))
                wxBell();
            return;
        }
    }
    const int inserted = editor.ReplaceTarget(replacement);
    if (inserted < 0)
        return;
    const int resume = findData_.GetFlags() & wxFR_DOWN ? start + inserted : start;
    editor.GotoPos(resume);
    if (start == end) {
        lastEmptyMatch_ = resume;
        emptyMatchRevision_ = editor.revision;
    }
    SelectNextMatch(editor);
}

void MainFrame::ReplaceAllMatches(Editor& editor)
{
    wxString term = findData_.GetFindString();
    if (editor.GetReadOnly() || term.empty())
        return;
    applicationStatus_.clear();
    if (!regexSearch_)
        term = SearchNewlines(std::move(term), editor);
    const auto replacement = SearchNewlines(findData_.GetReplaceString(), editor);
    if (regexSearch_) {
        wxString error;
        const auto hits = FindRegexHits(editor, term, SearchFlags(), replacement, error);
        if (!error.empty()) {
            ShowApplicationStatus(error);
            return;
        }
        editor.BeginUndoAction();
        for (auto hit = hits.rbegin(); hit != hits.rend(); ++hit) {
            editor.SetTargetRange(hit->start, hit->end);
            editor.ReplaceTarget(hit->replacement);
        }
        editor.EndUndoAction();
        if (hits.empty())
            wxBell();
        else
            ShowApplicationStatus(wxString::Format("Replacements: %zu", hits.size()));
        return;
    }
    editor.SetSearchFlags(SearchFlags());
    editor.BeginUndoAction();
    int count = 0;
    int position = 0;
    while (position <= editor.GetLength()) {
        editor.SetTargetRange(position, editor.GetLength());
        const int start = editor.SearchInTarget(term);
        if (start < 0)
            break;
        const bool empty = start == editor.GetTargetEnd();
        const int inserted = editor.ReplaceTarget(replacement);
        if (inserted < 0)
            break;
        ++count;
        position = start + inserted;
        if (empty) {
            if (position == editor.GetLength())
                break;
            position = editor.PositionAfter(position);
        }
    }
    editor.EndUndoAction();
    if (count)
        ShowApplicationStatus(wxString::Format("Replacements: %d", count));
    else
        wxBell();
}

void MainFrame::GoToLine()
{
    auto* editor = ActiveEditor();
    if (!editor)
        return;
    wxTextEntryDialog dialog(this, "Line number", "Go to Line");
    long line = 0;
    if (dialog.ShowModal() == wxID_OK && dialog.GetValue().ToLong(&line) && line > 0
        && line <= editor->GetLineCount())
        editor->GotoLine(static_cast<int>(line) - 1);
    editor->SetFocus();
}

}  // namespace edlite
