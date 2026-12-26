// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

#include <wx/filename.h>

#include <algorithm>

namespace edlite {
namespace {

void ConfigureArguments(const Settings& settings, wxArrayString& arguments)
{
    for (std::size_t i = arguments.size(); i > 0; --i) {
        const auto& argument = arguments[i - 1];
        const bool separate = argument == "--background-index" || argument == "-background-index";
        if (!separate && !argument.StartsWith("--background-index=") && !argument.StartsWith("-background-index="))
            continue;
        if (separate && i < arguments.size()
            && (arguments[i] == "true" || arguments[i] == "false" || arguments[i] == "1" || arguments[i] == "0"))
            arguments.RemoveAt(i);
        arguments.RemoveAt(i - 1);
    }
    arguments.Add(settings.clangdBackgroundIndex ? "--background-index" : "--background-index=false");
    // Early clangd completions can be lexical only until the headers are parsed.
    const bool hasParseMode = std::any_of(arguments.begin(), arguments.end(), [](const wxString& arg) {
        return arg == "--completion-parse" || arg.StartsWith("--completion-parse=")
            || arg == "-completion-parse" || arg.StartsWith("-completion-parse=");
    });
    if (!hasParseMode)
        arguments.Insert("--completion-parse=always", 0);
}

} // namespace

extern constexpr LanguageIntelligence CppIntelligence = [] {
    LanguageIntelligence cpp{
        Language::Cpp, &Settings::clangd,
        [](const wxString& path) { return wxString(wxFileName(path).GetExt() == "c" ? "c" : "cpp"); },
        ConfigureArguments
    };
    cpp.triggers = ".>/\"<";
    cpp.compoundMembers = {"::", "->"};
    cpp.serverRanksSuggestions = true;
    cpp.replyStatusPrefix = "clangd - ";
    return cpp;
}();

} // namespace edlite
