// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "FileStorage.h"

#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace edlite {

struct SessionTab {
    wxString path;
    TextEncoding encoding = TextEncoding::Utf8;
    int caret = 0;
    int anchor = 0;
    bool modified = false;
    std::string utf8;
    FileRevision revision;
    std::shared_ptr<const std::string> sharedUtf8;
};

struct SessionState {
    wxString folder;
    int activeTab = 0;
    bool cleanShutdown = false;
    std::vector<SessionTab> tabs;
};

// Used only when the user enables session recovery. State stays in the user's
// private application directory. Never load file paths listed here implicitly.
class SessionStore {
public:
    SessionStore() = default;
    ~SessionStore();

    bool Load(SessionState& session, wxString& error);
    bool Save(const SessionState& session, wxString& error);
    bool Clear(wxString& error);

    // The caller captures Scintilla text on the GUI thread. Serialization and
    // filesystem operations run in one worker that coalesces pending saves.
    void QueueSave(SessionState session);
    void QueueClear();
    bool Busy() const;
    wxString TakeError();

private:
    bool Open(const wxString& directory, wxString& error);
    bool SaveAt(const wxString& directory, const SessionState& session, wxString& error);
    bool ClearAt(const wxString& directory, wxString& error);
    void Queue(std::optional<SessionState> session);
    void StartWorker();
    void Work();

    std::mutex stateMutex_;
    wxString path_;
    FileRevision revision_;
    bool ready_ = false;
    bool readFailed_ = false;

    mutable std::mutex queueMutex_;
    std::condition_variable wake_;
    std::thread worker_;
    wxString queuedDirectory_;
    wxString asyncError_;
    std::optional<SessionState> pendingSave_;
    bool pendingClear_ = false;
    bool working_ = false;
    bool stopping_ = false;
};

}  // namespace edlite
