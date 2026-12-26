// SPDX-License-Identifier: GPL-3.0-only

#ifndef EDLITE_LANGUAGE_SERVER_H
#define EDLITE_LANGUAGE_SERVER_H

#include <wx/arrstr.h>
#include <wx/string.h>

#include <functional>
#include <memory>
#include <optional>
#include <vector>

// Columns in this interface count UTF-16 code units, as in the LSP default.
struct CompletionPosition {
    int line;
    int column;
};

struct CompletionRange {
    CompletionPosition start;
    CompletionPosition end;
};

struct CompletionEdit {
    CompletionRange range;
    wxString text;
};

struct CompletionItem {
    wxString label;
    wxString insertText;
    wxString detail;
    wxString filterText;
    std::optional<CompletionRange> range;
    std::vector<CompletionEdit> additionalEdits;
    wxString sortText;
};

struct CompletionBatch {
    std::vector<CompletionItem> items;
    bool incomplete = false;
    wxString error;
};

struct Diagnostic {
    CompletionRange range;
    int severity;
    wxString message;
};

struct HoverReply {
    wxString text;
    bool retryable = false;
};

struct CodeLocation {
    wxString path;
    CompletionRange range;
};

struct DefinitionReply {
    std::vector<CodeLocation> locations;
    wxString error;
};

int Utf16Length(const wxString& text);

// Call from the GUI thread. Callbacks also run on that thread.
class LanguageServer {
public:
    using StatusCallback = std::function<void(const wxString&)>;
    using CompletionCallback = std::function<void(CompletionBatch)>;
    using DiagnosticsCallback = std::function<void(const wxString&, const std::vector<Diagnostic>&)>;
    using HoverCallback = std::function<void(HoverReply)>;
    using DefinitionCallback = std::function<void(DefinitionReply)>;

    LanguageServer();
    ~LanguageServer();

    bool Start(const wxString& command, const wxArrayString& arguments,
               const wxString& rootDirectory, StatusCallback status,
               const wxString& pythonInterpreter = {}, DiagnosticsCallback diagnostics = {});
    void Stop();
    static bool HasShuttingDownProcesses();
    bool IsRunning() const;
    bool IsReady() const;

    void SetDocument(const wxString& path, const wxString& languageId,
                     const wxString& text);
    void SaveDocument(const wxString& path);
    void CloseDocument(const wxString& path);

    // A new request supersedes an older request, including during startup.
    void Complete(const wxString& path, int line, int utf16Column,
                  CompletionCallback callback, const wxString& triggerCharacter = {},
                  bool retriggerIncomplete = false);
    void CancelCompletion();
    void Hover(const wxString& path, int line, int utf16Column, HoverCallback callback);
    void CancelHover();
    void Definition(const wxString& path, int line, int utf16Column, DefinitionCallback callback);
    void CancelDefinition();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

#endif
