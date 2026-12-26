// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "Settings.h"

#include <array>
#include <initializer_list>
#include <string_view>

namespace edlite {

struct LocalSymbols {
    wxString Settings::*libraryRoots;
    bool ignoreCase;
    bool (*acceptsExtension)(std::string_view extension);
    bool (*readContents)(std::string_view extension, bool library);
    // At punctuation, return the position after a comment or literal, or position itself.
    std::size_t (*skipText)(std::string_view source, std::size_t position);
    const char* builtins;
};

// Built-in modules describe language-specific behavior. The editor owns
// documents, processes, request scheduling, and the user interface.
struct LanguageIntelligence {
    Language language = Language::Plain;
    ServerSettings Settings::*server = nullptr;
    wxString (*documentId)(const wxString& path) = nullptr;
    void (*configureArguments)(const Settings&, wxArrayString&) = nullptr;
    wxString Settings::*interpreter = nullptr;
    const LocalSymbols* localSymbols = nullptr;
    std::string_view triggers = ".";
    std::array<std::string_view, 2> compoundMembers{};
    bool serverRanksSuggestions = false;
    const char* replyStatusPrefix = nullptr;
};

std::initializer_list<const LanguageIntelligence*> IntelligenceModules() noexcept;
const LanguageIntelligence& IntelligenceFor(Language language) noexcept;

inline bool IsIdentifierStart(int ch)
{
    return (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

inline bool IsAsciiIdentifier(int ch)
{
    return IsIdentifierStart(ch) || (ch >= '0' && ch <= '9');
}

inline bool IsIdentifierByte(int ch)
{
    return ch >= 128 || IsAsciiIdentifier(ch);
}

inline bool IsHorizontalSpace(int ch)
{
    return ch == ' ' || ch == '\t';
}

inline bool IsLineBreak(int ch)
{
    return ch == '\n' || ch == '\r';
}

std::size_t EndOfLine(std::string_view source, std::size_t position);
std::size_t SkipQuotedText(std::string_view source, std::size_t position, bool backslashEscapes = false);

} // namespace edlite
