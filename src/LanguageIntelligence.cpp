// SPDX-License-Identifier: GPL-3.0-only

#include "LanguageIntelligence.h"

#include <algorithm>

namespace edlite {

extern const LanguageIntelligence PythonIntelligence;
extern const LanguageIntelligence CppIntelligence;
extern const LanguageIntelligence RustIntelligence;
extern const LanguageIntelligence GoIntelligence;
extern const LanguageIntelligence JavaScriptIntelligence;
extern const LanguageIntelligence VhdlIntelligence;
extern const LanguageIntelligence MatlabIntelligence;

std::initializer_list<const LanguageIntelligence*> IntelligenceModules() noexcept
{
    static const std::initializer_list<const LanguageIntelligence*> modules{
        &PythonIntelligence, &CppIntelligence, &RustIntelligence, &GoIntelligence,
        &JavaScriptIntelligence, &VhdlIntelligence, &MatlabIntelligence
    };
    return modules;
}

const LanguageIntelligence& IntelligenceFor(Language language) noexcept
{
    for (const auto* module : IntelligenceModules()) {
        if (module->language == language)
            return *module;
    }
    static const LanguageIntelligence none;
    return none;
}

std::size_t EndOfLine(std::string_view source, std::size_t position)
{
    return std::min(source.find_first_of("\r\n", position), source.size());
}

std::size_t SkipQuotedText(std::string_view source, std::size_t position, bool backslashEscapes)
{
    const char quote = source[position++];
    while (position < source.size() && !IsLineBreak(source[position])) {
        if (backslashEscapes && source[position] == '\\' &&
            position + 1 < source.size() && !IsLineBreak(source[position + 1])) {
            position += 2;
            continue;
        }
        if (source[position++] == quote) {
            if (position == source.size() || source[position] != quote)
                break;
            ++position;
        }
    }
    return position;
}

} // namespace edlite
