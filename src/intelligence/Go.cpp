// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

namespace edlite {

extern constexpr LanguageIntelligence GoIntelligence{
    Language::Go, &Settings::gopls,
    [](const wxString&) { return wxString("go"); }
};

} // namespace edlite
