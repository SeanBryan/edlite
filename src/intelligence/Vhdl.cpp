// SPDX-License-Identifier: GPL-3.0-only

#include "../LanguageIntelligence.h"

#include <algorithm>

namespace edlite {
namespace {

std::size_t SkipText(std::string_view source, std::size_t position)
{
    if (source.compare(position, 2, "--") == 0)
        return EndOfLine(source, position);
    if (source.compare(position, 2, "/*") == 0) {
        const auto end = source.find("*/", position + 2);
        return end == std::string_view::npos ? source.size() : end + 2;
    }
    const char ch = source[position];
    if (ch == '"')
        return SkipQuotedText(source, position);
    if (ch == '\\') {
        // Extended identifiers do not fit Scintilla's word-based list.
        const auto end = source.find('\\', position + 1);
        return std::min(EndOfLine(source, position),
                        end == std::string_view::npos ? source.size() : end + 1);
    }
    // An attribute such as x'event stays available as a word.
    return ch == '\'' && position + 2 < source.size() && source[position + 2] == '\''
        ? position + 3 : position;
}

constexpr LocalSymbols symbols{
    &Settings::vhdlRoots, true,
    [](std::string_view ext) { return ext == ".vhd" || ext == ".vhdl" || ext == ".vho" || ext == ".vht"; },
    nullptr, SkipText,
    R"(
            abs access after alias all and architecture array assert assume attribute begin bit
            bit_vector block body boolean buffer bus case component configuration constant
            context cover default disconnect downto else elsif end entity error
            event exit file for force function generate generic group guarded ieee if impure in
            inertial inout integer is label library linkage literal loop map math_complex math_real
            mod nand natural new next nor not note null numeric_bit numeric_std numeric_std_unsigned
            of on open or others out package port positive postponed procedure process protected
            pure range read real record register reject release rem report resize return
            rising_edge rol ror select severity shared signal signed sla sll sra srl std std_logic
            std_logic_1164 std_logic_vector std_ulogic std_ulogic_vector std_match std_logic_textio
            stable string subtype textio then time to to_hstring to_integer to_signed to_slv
            to_stdlogicvector to_string to_unsigned transport type unaffected units unsigned until
            use variable wait warning when while with work write writeline readline xnor xor
            falling_edge line text image length left right low high reverse_range now failure
        )"
};

} // namespace

extern constexpr LanguageIntelligence VhdlIntelligence = [] {
    LanguageIntelligence vhdl{Language::Vhdl};
    vhdl.localSymbols = &symbols;
    return vhdl;
}();

} // namespace edlite
