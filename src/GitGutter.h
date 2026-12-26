// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "GitChanges.h"

#include <chrono>
#include <future>
#include <memory>
#include <wx/timer.h>
#include <wx/weakref.h>

namespace edlite {

class Editor;

class GitGutter : public wxEvtHandler {
public:
    GitGutter();
    ~GitGutter() override;

    void Show(Editor* editor, const wxString& project);
    void Changed(const Editor& editor);
    void Refresh();
    void Stop();
    const wxString& Status() const { return status_; }

private:
    void Update(wxTimerEvent&);
    void PaintPending();

    wxWeakRef<Editor> editor_;
    wxString project_;
    wxString path_;
    wxString status_;
    wxTimer timer_{this};
    using Clock = std::chrono::steady_clock;
    Clock::time_point due_ = Clock::time_point::max();
    std::shared_ptr<std::atomic<bool>> cancel_;
    std::future<GitChanges> job_;
    std::vector<GitLineChange> pending_;
    std::size_t nextMark_ = 0;
};

}  // namespace edlite
