// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <string>
#include <string_view>
#include <vector>
#include <wx/string.h>

namespace edlite {

enum class GitChangeKind { Added, Modified, Deleted };

struct GitLineChange {
    int line;
    GitChangeKind kind;
};

struct GitChanges {
    std::vector<GitLineChange> lines;
    wxString status;
    bool available = false;
};

// Read the staged file as UTF-8. A new file has an empty baseline.
bool ReadGitBaseline(const wxString& project, const wxString& file, std::string& baseline,
                     wxString& error, const std::atomic<bool>& cancel);

// Compare the buffer with the staged version of the file. Call on a worker.
GitChanges FindGitChanges(const wxString& project, const wxString& file, std::string_view utf8,
                         const std::atomic<bool>& cancel);

}  // namespace edlite
