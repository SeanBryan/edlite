// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

#include <wx/filename.h>

namespace edlite {
namespace {

wxString DocumentId(const wxString& path)
{
    const wxString suffix = wxFileName(path).GetExt().Lower();
    if (suffix == "tsx")
        return "typescriptreact";
    if (suffix == "ts" || suffix == "mts" || suffix == "cts")
        return "typescript";
    return suffix == "jsx" ? "javascriptreact" : "javascript";
}

} // namespace

extern constexpr LanguageIntelligence JavaScriptIntelligence{
    Language::JavaScript, &Settings::typescriptServer, DocumentId
};

} // namespace edlite
