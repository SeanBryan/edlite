// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "Completion.h"

#include <wx/weakref.h>

namespace edlite {

// Read-only preview with its own document. The source editor remains editable.
class Minimap : public wxStyledTextCtrl {
public:
    Minimap(wxWindow* parent, const Settings& settings);
    ~Minimap() override;

    void SetSource(Editor* editor);
    void ApplyAppearance(const Settings& settings);

private:
    void RefreshFromSource();
    void UpdateViewportMarkers(int first, int last);
    void OnSourceUpdate(wxStyledTextEvent& event);
    void OnClick(wxMouseEvent& event);
    void OnWheel(wxMouseEvent& event);

    wxWeakRef<Editor> source_;
    wxTimer refresh_;
    wxFont font_;
    Palette colors_ = DefaultPalette();
    Language language_ = Language::Plain;
    unsigned long revision_ = 0;
    unsigned long pendingRevision_ = 0;
    int firstSourceLine_ = 0;
    int lastSourceLine_ = -1;
    int markedFirst_ = -1;
    int markedLast_ = -1;
    int wheelRemainder_ = 0;
};

}  // namespace edlite
