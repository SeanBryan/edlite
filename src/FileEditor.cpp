// SPDX-License-Identifier: GPL-3.0-only

#include "FileEditor.h"

#include <algorithm>
#include <limits>
#include <utility>

namespace edlite {
namespace {

void SetBuffer(Editor& editor, const std::string& text)
{
    const auto firstBreak = text.find_first_of("\r\n");
    if (firstBreak != std::string::npos) {
        const bool crlf = text.compare(firstBreak, 2, "\r\n") == 0;
        editor.SetEOLMode(crlf ? wxSTC_EOL_CRLF
            : text[firstBreak] == '\n' ? wxSTC_EOL_LF : wxSTC_EOL_CR);
    }
    editor.SetTextRaw(text.c_str());
}

struct IndentMarker {
    int line;
    int offset;
    bool followsText;
};

IndentMarker MarkIndentPosition(const Editor& editor, int position, bool keepLineStart)
{
    const int line = editor.LineFromPosition(position);
    const int start = editor.PositionFromLine(line);
    const int text = editor.GetLineIndentPosition(line);
    const bool followsText = position >= text && (position != start || !keepLineStart);
    return {line, position - (followsText ? text : start), followsText};
}

int RestoreIndentPosition(const Editor& editor, IndentMarker marker)
{
    const int start = editor.PositionFromLine(marker.line);
    const int text = editor.GetLineIndentPosition(marker.line);
    return marker.followsText ? text + marker.offset : std::min(start + marker.offset, text);
}

}  // namespace

FileEditor::FileEditor(wxWindow* parent, const Settings& settings) : Editor(parent, settings)
{
    Bind(wxEVT_STC_MODIFIED, &FileEditor::OnIndentUndo, this);
}

void FileEditor::EmptyUndoBuffer()
{
    Editor::EmptyUndoBuffer();
    indentHistory_.fill({});
    undoSelection_.reset();
    ++selectionGeneration_;
}

void FileEditor::ApplyEditingSettings(const Settings& settings)
{
    const bool tabs = settings.hardTabs || language == Language::Make || language == Language::Go;
    SetTabWidth(settings.indentWidth);
    SetIndent(settings.indentWidth);
    SetUseTabs(tabs);
    SetMarginType(2, wxSTC_MARGIN_SYMBOL);
    SetMarginMask(2, wxSTC_MASK_FOLDERS);
    SetMarginSensitive(2, true);
    SetMarginWidth(2, FromDIP(13));
    const auto foreground = settings.colors[static_cast<std::size_t>(ColorRole::Text)];
    const auto background = settings.colors[static_cast<std::size_t>(ColorRole::Background)];
    MarkerDefine(wxSTC_MARKNUM_FOLDER, wxSTC_MARK_BOXPLUS, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDEROPEN, wxSTC_MARK_BOXMINUS, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDEREND, wxSTC_MARK_BOXPLUSCONNECTED, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDEROPENMID, wxSTC_MARK_BOXMINUSCONNECTED, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDERMIDTAIL, wxSTC_MARK_TCORNER, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDERTAIL, wxSTC_MARK_LCORNER, background, foreground);
    MarkerDefine(wxSTC_MARKNUM_FOLDERSUB, wxSTC_MARK_VLINE, background, foreground);
    SetMultipleSelection(true);
    SetAdditionalSelectionTyping(true);
    SetMultiPaste(wxSTC_MULTIPASTE_EACH);
}

void FileEditor::ApplyFile(TextFile file, const Settings& settings)
{
    encoding = file.encoding;
    diskRevision = std::move(file.revision);
    recovered = false;
    SetBuffer(*this, file.utf8);
    if (!languageOverride)
        language = DetectLanguage(path, GetLine(0));
    ApplyAppearance(settings);
    ApplyEditingSettings(settings);
    EmptyUndoBuffer();
    SetSavePoint();
    GotoPos(0);
}

FileEditor::EditorSelection FileEditor::CaptureSelection() const
{
    const int mode = GetSelectionMode();
    if (SelectionIsRectangle()) {
        return {GetRectangularSelectionAnchor(), GetRectangularSelectionCaret(), mode,
                GetRectangularSelectionAnchorVirtualSpace(), GetRectangularSelectionCaretVirtualSpace()};
    }
    return {GetAnchor(), GetCurrentPos(), mode};
}

void FileEditor::RestoreSelection(const EditorSelection& selection)
{
    SetSelectionMode(selection.mode);
    if (selection.IsRectangle()) {
        SetRectangularSelectionAnchor(selection.anchor);
        SetRectangularSelectionAnchorVirtualSpace(selection.anchorSpace);
        SetRectangularSelectionCaret(selection.caret);
        SetRectangularSelectionCaretVirtualSpace(selection.caretSpace);
    } else {
        // The wxWidgets SetSelection(from, to) wrapper expects an ordered
        // range. Setting the caret separately also preserves reverse selections.
        SetEmptySelection(selection.anchor);
        SetCurrentPos(selection.caret);
    }
    EnsureCaretVisible();
}

void FileEditor::OnIndentUndo(wxStyledTextEvent& event)
{
    const int flags = event.GetModificationType();
    const bool undo = flags & wxSTC_PERFORMED_UNDO;
    const bool redo = flags & wxSTC_PERFORMED_REDO;
    if (!undo && !redo && (flags & (wxSTC_MOD_INSERTTEXT | wxSTC_MOD_DELETETEXT)))
        ++selectionGeneration_;

    if ((undo || redo) && (flags & wxSTC_MOD_CONTAINER)) {
        const int token = event.GetToken();
        if (token >= 0) {
            const auto& action = indentHistory_[static_cast<std::size_t>(token) % indentHistory_.size()];
            if (action.token == token)
                undoSelection_ = undo ? action.before : action.after;
        }
    }
    if (flags & wxSTC_LASTSTEPINUNDOREDO) {
        const auto generation = ++selectionGeneration_;
        if (undoSelection_) {
            const auto selection = *undoSelection_;
            undoSelection_.reset();
            // Scintilla sets its own caret after the undo notifications return.
            CallAfter([this, selection, generation] {
                if (generation == selectionGeneration_)
                    RestoreSelection(selection);
            });
        }
    }
    event.Skip();
}

void FileEditor::ChangeIndent(bool increase)
{
    if (GetReadOnly())
        return;

    const auto before = CaptureSelection();
    const int start = std::min(before.anchor, before.caret);
    const int end = std::max(before.anchor, before.caret);
    const int firstLine = LineFromPosition(start);
    int lastLine = LineFromPosition(end);
    // A stream selection ending at the next line's start excludes that line.
    if (!before.IsRectangle() && lastLine > firstLine && end == PositionFromLine(lastLine))
        --lastLine;

    const auto anchorMarker = MarkIndentPosition(*this, before.anchor, !GetSelectionEmpty());
    const auto caretMarker = MarkIndentPosition(*this, before.caret, !GetSelectionEmpty());
    const int indent = GetIndent() > 0 ? GetIndent() : GetTabWidth();
    const int change = increase ? indent : -indent;
    bool changed = false;

    BeginUndoAction();
    for (int line = firstLine; line <= lastLine; ++line) {
        const int current = GetLineIndentation(line);
        const int next = std::max(0, current + change);
        if (next != current) {
            SetLineIndentation(line, next);
            changed = true;
        }
    }
    if (changed) {
        auto after = before;
        after.anchor = RestoreIndentPosition(*this, anchorMarker);
        after.caret = RestoreIndentPosition(*this, caretMarker);
        if (GetUndoCollection() && nextIndentToken_ < std::numeric_limits<int>::max()) {
            const int token = nextIndentToken_++;
            indentHistory_[static_cast<std::size_t>(token) % indentHistory_.size()] = {token, before, after};
            AddUndoAction(token, 0);
        }
        RestoreSelection(after);
    }
    EndUndoAction();
}

}  // namespace edlite
