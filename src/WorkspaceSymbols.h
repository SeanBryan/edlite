// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <memory>
#include <vector>
#include <wx/string.h>

namespace edlite {

enum class Language;
struct Settings;

// A worker builds identifier indexes for local completion modules.
class WorkspaceSymbols {
public:
    WorkspaceSymbols();
    ~WorkspaceSymbols();

    WorkspaceSymbols(const WorkspaceSymbols&) = delete;
    WorkspaceSymbols& operator=(const WorkspaceSymbols&) = delete;

    // Schedule({}) clears the project and library indexes.
    bool Schedule(const wxString& projectRoot, const Settings* settings = nullptr,
                  const wxString& currentFile = {});

    std::vector<wxString> Complete(Language language, const wxString& prefix,
                                   const wxString& currentFileText = {}) const;

private:
    class Worker;
    std::unique_ptr<Worker> worker_;
};

} // namespace edlite
