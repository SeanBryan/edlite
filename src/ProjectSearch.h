// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <map>
#include <string>
#include <vector>
#include <wx/string.h>

namespace edlite {

struct ProjectMatch {
    wxString path;
    wxString label;
};

struct ProjectResults {
    std::vector<ProjectMatch> matches;
    wxString error;
    bool limited = false;
};

// List once per Quick Open dialog and filter the returned labels in memory.
ProjectResults ListProjectFiles(const wxString& root, const std::atomic<bool>& cancel);

struct ProjectGitStatus {
    std::map<wxString, wxString> labels; // Absolute paths; see ReadProjectGitStatus.
    wxString error;
    bool available = false;
    bool limited = false;
};

// Read a standard local Git index. Labels describe untracked paths (?),
// conflicts (U), intent to add (A), or worktree metadata changes (~).
ProjectGitStatus ReadProjectGitStatus(const wxString& root, const std::atomic<bool>& cancel);

struct GitIndexFile {
    wxString directory;
    std::string objectId;
    wxString error;
};

// Resolve the nearest standalone Git index inside root. An empty object ID
// with a directory and no error means the path is new or marked intent-to-add.
GitIndexFile ReadGitIndexFile(const wxString& root, const wxString& file,
                              const std::atomic<bool>& cancel);

}  // namespace edlite
