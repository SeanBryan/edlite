// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <vector>
#include <wx/string.h>

namespace edlite {

class Editor;

void ToggleComment(Editor& editor, bool block);
void SelectNextOccurrence(Editor& editor);

struct RegexHit {
    int start;
    int end;
    wxString replacement;
};

// Regex matches are line-based. Scintilla supplies literal multiline search.
std::optional<RegexHit> FindRegexStep(Editor& editor, const wxString& pattern, int flags,
                                     int position, bool forward, wxString& error);
std::optional<RegexHit> FindRegexSelection(Editor& editor, const wxString& pattern, int flags,
                                          int start, int end, const wxString& replacement, wxString& error);
std::vector<RegexHit> FindRegexHits(Editor& editor, const wxString& pattern, int flags,
                                   const wxString& replacement, wxString& error);

}  // namespace edlite
