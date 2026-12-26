// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "LanguageServer.h"
#include "Settings.h"
#include "WorkspaceSymbols.h"

#include <wx/stc/stc.h>
#include <wx/timer.h>

#include <list>
#include <optional>

namespace edlite {

struct HoverRange {
    int start;
    int end;
    wxString diagnostic;

    bool operator==(const HoverRange& other) const
    {
        return start == other.start && end == other.end && diagnostic == other.diagnostic;
    }
};

class Editor : public wxStyledTextCtrl {
public:
    explicit Editor(wxWindow* parent, const Settings& settings);
    void ApplyAppearance(const Settings& settings);
    void ShowDiagnostics(const std::vector<Diagnostic>& diagnostics);
    void ClearDiagnostics();
    std::optional<HoverRange> HoverRangeAt(int position);
    std::optional<int> PositionFromLsp(CompletionPosition position);

    wxString path;
    Language language = Language::Plain;
    unsigned long revision = 0;
    unsigned long suggestionRevision = 0;
    int suggestionCaret = -1;
    std::vector<CompletionItem> suggestions;

private:
    struct DiagnosticMark {
        int start;
        int end;
        int severity;
        wxString message;
    };
    std::vector<DiagnosticMark> diagnosticMarks_;
};

class Completion {
public:
    explicit Completion(const Settings& settings);
    ~Completion();
    void SetProject(const wxString& folder);
    void SetWorkspaceTrusted(bool trusted);
    void StopAll();
    bool HasShuttingDownProcesses() const { return LanguageServer::HasShuttingDownProcesses(); }
    void Activate(Editor* editor);
    void Forget(Editor& editor);
    void Saved(Editor& editor);
    void SettingsChanged();
    void RetryUnavailableServers();
    void CharacterAdded(Editor& editor, int character);
    void TextChanged(Editor& editor);
    void CaretChanged(Editor& editor);
    void TrackHover(Editor& editor, const wxMouseEvent& event);
    void RefreshHover(Editor& editor);
    void LeaveHover(Editor& editor);
    void InspectSymbol();
    void Request();
    void Select(Editor& editor, wxStyledTextEvent& event);
    void RequestDefinition(const std::vector<Editor*>& workspaceEditors,
                           LanguageServer::DefinitionCallback callback);
    wxString Status() const;

private:
    struct SyncedDocument {
        Editor* editor;
        wxString path;
        unsigned long revision;
    };

    struct ServerSession {
        LanguageServer server;
        wxString root;
        wxString status;
        std::vector<SyncedDocument> documents;
        Language language;
        bool attempted = false;
    };

    struct CachedCompletions {
        int prefixStart;
        int caret;
        int column;
        unsigned long revision;
        wxString prefix;
        std::vector<CompletionItem> items;
    };

    struct IncompleteList {
        int prefixStart;
        wxString prefix;
        unsigned long revision;
    };

    struct HoverTarget {
        HoverRange range;
        int position;
        int inspectPosition = -1;
        bool pending = false;
        bool visible = false;
        bool retried = false;
    };

    void Request(bool manual, const wxString& trigger);
    void SyncDocument();
    void SyncDocument(ServerSession& session, Editor& editor);
    void Cancel();
    void TrackHoverAt(Editor& editor, int position);
    bool HoverAllowed(Editor& editor) const;
    bool HoverStillValid(Editor& editor);
    void CancelHover();
    void ShowHover();
    void RequestHover(Editor& editor, int position, bool firstPosition);
    void ShowHoverTip(Editor& editor, wxString text);
    void ShowDiagnostics(ServerSession& session, const wxString& path,
                         const std::vector<Diagnostic>& diagnostics);
    void SelectSession();
    wxString RootForEditor(const Editor& editor) const;
    void StopSession(ServerSession& session);
    const ServerSettings* ServerConfig(Language language) const noexcept;
    bool ShowCachedSuggestions(Editor& editor, int start, int caret, const wxString& prefix);
    Editor* editor_ = nullptr;
    wxString folder_;
    bool workspaceTrusted_ = false;
    wxString symbolRoot_;
    const Settings& settings_;
    WorkspaceSymbols symbols_;
    std::list<ServerSession> sessions_;
    ServerSession* activeSession_ = nullptr;
    wxEvtHandler timers_;
    wxTimer typing_;
    wxTimer syncing_;
    wxTimer hovering_;
    wxString trigger_;
    int requestedCaret_ = -1;
    std::optional<IncompleteList> incomplete_;
    std::optional<CachedCompletions> cached_;
    std::optional<HoverTarget> hover_;
    unsigned long hoverGeneration_ = 0;

    ServerSession* Session() const noexcept { return activeSession_; }
    void UpdateSymbols(bool refresh = false);
    bool StartServer(ServerSession& session);
};

}  // namespace edlite
