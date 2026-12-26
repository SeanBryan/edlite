// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <array>
#include <cstddef>
#include <vector>

#include <wx/colour.h>
#include <wx/string.h>

class wxFont;
class wxStyledTextCtrl;

namespace edlite {

enum class Language {
    Plain, Csv, Python, Cpp, Vhdl, Matlab, Java, JavaScript, CSharp, Go,
    Rust, Swift, Kotlin, Dart, Ruby, Perl, R, Julia, Lua, Bash, Batch,
    PowerShell, Sql, Html, Xml, Php, Css, Json, Yaml, Toml, Ini, Markdown,
    Latex, Make, CMake, Fortran, Verilog, Assembly, Tcl, VisualBasic, Haskell,
    Pascal, Diff
};

enum class ColorRole {
    Text, Background, Comment, Keyword, String, Number, Operator, Type,
    Preprocessor, Error, UnterminatedString, SystemCommand,
    Csv1, Csv2, Csv3, Csv4, Csv5, Csv6, Count
};

using Palette = std::array<wxColour, static_cast<std::size_t>(ColorRole::Count)>;

Language DetectLanguage(const wxString& path, const wxString& firstLine = {});
wxString LanguageName(Language language);
std::vector<Language> SupportedLanguages();
Palette DefaultPalette();
Palette DarkPalette();
wxString ColorRoleLabel(ColorRole role);
std::array<bool, 256> CommentStyles(Language language);

void ConfigureHighlighting(wxStyledTextCtrl& editor, Language language,
                           const wxFont& font, const Palette& palette, bool folding = false);

// Call from wxEVT_STC_STYLENEEDED when the editor contains CSV.
void StyleCsv(wxStyledTextCtrl& editor, int endPosition);

}  // namespace edlite
