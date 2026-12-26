// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "Completion.h"
#include "FileStorage.h"

#include <array>
#include <memory>
#include <optional>

namespace edlite {

class FileEditor : public Editor {
public:
    FileEditor(wxWindow* parent, const Settings& settings);

    void ChangeIndent(bool increase);
    void EmptyUndoBuffer();
    void ApplyEditingSettings(const Settings& settings);
    void ApplyFile(TextFile file, const Settings& settings);
    TextEncoding encoding = TextEncoding::Utf8;
    FileRevision diskRevision;
    bool recovered = false;
    bool languageOverride = false;
    std::shared_ptr<const std::string> recoveryText;
    unsigned long recoveryRevision = 0;

private:
    struct EditorSelection {
        int anchor;
        int caret;
        int mode;
        int anchorSpace = 0;
        int caretSpace = 0;

        bool IsRectangle() const
        {
            return mode == wxSTC_SEL_RECTANGLE || mode == wxSTC_SEL_THIN;
        }
    };

    struct IndentAction {
        int token = -1;
        EditorSelection before;
        EditorSelection after;
    };

    EditorSelection CaptureSelection() const;
    void RestoreSelection(const EditorSelection& selection);
    void OnIndentUndo(wxStyledTextEvent& event);

    std::array<IndentAction, 512> indentHistory_{};
    int nextIndentToken_ = 0;
    std::optional<EditorSelection> undoSelection_;
    unsigned long selectionGeneration_ = 0;
};

}  // namespace edlite
