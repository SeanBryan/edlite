// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

namespace edlite {

extern constexpr LanguageIntelligence RustIntelligence = [] {
    LanguageIntelligence rust{
        Language::Rust, &Settings::rustAnalyzer,
        [](const wxString&) { return wxString("rust"); }
    };
    rust.compoundMembers = {"::"};
    return rust;
}();

} // namespace edlite
