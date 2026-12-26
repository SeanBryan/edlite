// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <wx/event.h>
#include <wx/string.h>
#include <wx/timer.h>

#include <array>
#include <memory>
#include <optional>
#include <vector>

namespace edlite {

class Editor;
struct Settings;

struct SpellingSuggestions {
    int start;
    int end;
    wxString original;
    std::vector<wxString> words;
};

// Owns one optional dictionary and checks the active editor in bounded UI slices.
class SpellCheck : public wxEvtHandler {
public:
    explicit SpellCheck(const Settings& settings);
    ~SpellCheck() override;

    void ApplySettings();
    void Activate(Editor* editor);
    void Forget(Editor& editor);
    void TextChanged(Editor& editor);
    std::optional<SpellingSuggestions> SuggestionsAt(Editor& editor, int position);
    const wxString& Status() const { return status_; }

private:
    class Dictionary;
    void Tick(wxTimerEvent&);
    void CheckRange(int start, int end);
    void ClearMarks();

    const Settings& settings_;
    Editor* editor_ = nullptr;
    std::unique_ptr<Dictionary> dictionary_;
    wxString dictionaryPath_;
    wxString status_;
    wxTimer timer_;
    std::array<bool, 256> comments_{};
    int cursor_ = -1;
    int scanEnd_ = 0;
    int wrapEnd_ = 0;
    bool plainText_ = false;
};

}  // namespace edlite
