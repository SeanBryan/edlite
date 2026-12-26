// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <optional>
#include <string>
#include <vector>
#include <wx/arrstr.h>

class wxProcess;
struct wxExecuteEnv;

namespace edlite {

struct ProcessLaunch {
    std::vector<std::wstring> arguments;
#ifdef __WXMSW__
    wxString batchCommand;
#endif

    long Start(int flags, wxProcess* child, const wxExecuteEnv& environment) const;
};

// Bare names are resolved only through absolute PATH entries.
std::optional<ProcessLaunch> PrepareProcessLaunch(const wxString& program, const wxArrayString& arguments,
                                                  const wxString& workingDirectory, wxString& error);

}  // namespace edlite
