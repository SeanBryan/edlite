// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "Highlighting.h"

#include <cstddef>
#include <wx/arrstr.h>
#include <wx/font.h>

class wxWindow;

namespace edlite {

struct ServerSettings {
    bool enabled = true;
    wxString executable;
    wxString arguments;  // One argument per line, with no shell expansion.

    wxArrayString ArgumentList() const;
    bool operator==(const ServerSettings& other) const
    {
        return enabled == other.enabled && executable == other.executable && arguments == other.arguments;
    }
};

struct Settings {
    Settings();
    static constexpr int maxCompletionDelayMs = 5000;
    static constexpr int minMinimapZoom = 15;
    static constexpr int maxMinimapZoom = 100;
    static constexpr std::size_t maxTrustedFolders = 256;

    wxFont font;
    Palette colors = DefaultPalette();
    bool spellCheck = false;
    wxString spellDictionary;
    int minimapOpacity = 55;
    int minimapZoom = 36;
    int indentWidth = 4;
    bool hardTabs = false;
    bool autoIndent = true;
    bool rememberSession = false;
    bool clangdBackgroundIndex = false;
    bool automaticCompletion = true;
    int completionDelayMs = 20;
    ServerSettings pyrefly{true, "pyrefly", ""};
    ServerSettings clangd{true, "clangd", "-j=2"};
    ServerSettings rustAnalyzer{false, "rust-analyzer", ""};
    ServerSettings gopls{false, "gopls", ""};
    ServerSettings typescriptServer{false, "typescript-language-server", "--stdio"};
    wxString pythonInterpreter;
    wxString vhdlRoots;
    wxString matlabRoots;
    wxArrayString trustedFolders;

    void Load();
    bool Save() const;
};

int TrustedFolderIndex(const wxArrayString& folders, const wxString& path);
wxString CanonicalTrustDirectory(const wxString& path);

// Changes are committed to the supplied copy only after the user clicks OK.
bool EditSettings(wxWindow* parent, Settings& settings);

}  // namespace edlite
