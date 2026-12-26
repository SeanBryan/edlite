// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

namespace edlite {

extern constexpr LanguageIntelligence PythonIntelligence{
    Language::Python, &Settings::pyrefly,
    [](const wxString&) { return wxString("python"); },
    [](const Settings&, wxArrayString& arguments) { arguments.Insert("lsp", 0); },
    &Settings::pythonInterpreter
};

} // namespace edlite
