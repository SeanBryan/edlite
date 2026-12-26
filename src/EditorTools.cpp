// SPDX-License-Identifier: GPL-3.0-only

#include "EditorTools.h"

#include "Completion.h"
#include "RegexSearch.h"

#include <algorithm>
#include <string_view>

namespace edlite {
namespace {

struct Comments {
    const char* line;
    const char* open;
    const char* close;
};

Comments CommentTokens(Language language)
{
    switch (language) {
    case Language::Python: case Language::Ruby: case Language::Perl: case Language::R:
    case Language::Bash: case Language::Make:
    case Language::CMake: case Language::Yaml: case Language::Toml: case Language::Tcl:
        return {"#", "", ""};
    case Language::Julia:
        return {"#", "#=", "=#"};
    case Language::PowerShell:
        return {"#", "<#", "#>"};
    case Language::Vhdl:
        return {"--", "", ""};
    case Language::Sql:
        return {"--", "/*", "*/"};
    case Language::Lua:
        return {"--", "--[[", "]]"};
    case Language::Haskell:
        return {"--", "{-", "-}"};
    case Language::Matlab: case Language::Latex:
        return {"%", "", ""};
    case Language::Fortran:
        return {"!", "", ""};
    case Language::Ini: case Language::Assembly:
        return {";", "", ""};
    case Language::VisualBasic:
        return {"'", "", ""};
    case Language::Batch:
        return {"REM ", "", ""};
    case Language::Html: case Language::Xml: case Language::Markdown:
        return {"", "<!--", "-->"};
    case Language::Css:
        return {"", "/*", "*/"};
    case Language::Cpp: case Language::Java: case Language::JavaScript: case Language::CSharp:
    case Language::Rust: case Language::Go: case Language::Swift: case Language::Kotlin:
    case Language::Dart: case Language::Verilog: case Language::Php:
        return {"//", "/*", "*/"};
    case Language::Pascal:
        return {"//", "(*", "*)"};
    default:
        return {"", "", ""};
    }
}

void Replace(Editor& editor, int first, int last, const wxString& text)
{
    editor.SetTargetRange(first, last);
    editor.ReplaceTarget(text);
}

int ByteCount(const wxString& text)
{
    return static_cast<int>(text.utf8_str().length());
}

RegexSearch CompileRegex(const wxString& pattern, int flags)
{
    const auto utf8 = pattern.utf8_str();
    return RegexSearch(std::string_view(utf8.data() ? utf8.data() : "", utf8.length()),
                       flags & wxSTC_FIND_MATCHCASE, flags & wxSTC_FIND_WHOLEWORD);
}

std::string_view PointAtLine(Editor& editor, int line, int start)
{
    const int length = editor.GetLineEndPosition(line) - start;
    if (length <= 0)
        return {};
    const auto bytes = reinterpret_cast<const char*>(editor.GetRangePointer(start, length));
    return bytes ? std::string_view(bytes, static_cast<std::size_t>(length)) : std::string_view();
}

RegexHit MakeHit(int lineStart, RegexMatch match, wxString replacement = {})
{
    return {lineStart + static_cast<int>(match.start), lineStart + static_cast<int>(match.end),
            std::move(replacement)};
}

wxString ReplaceWith(const RegexSearch& expression, const wxString& replacement)
{
    const auto utf8 = replacement.utf8_str();
    const auto expanded = expression.Expand(std::string_view(utf8.data() ? utf8.data() : "", utf8.length()));
    return wxString::FromUTF8(expanded.data(), expanded.size());
}

}  // namespace

void ToggleComment(Editor& editor, bool block)
{
    if (editor.GetReadOnly())
        return;
    const auto tokens = CommentTokens(editor.language);
    const wxString line = tokens.line;
    const wxString opening = tokens.open;
    const wxString closing = tokens.close;
    if (line.empty() && opening.empty())
        return;
    const int first = editor.GetSelectionStart();
    const int last = editor.GetSelectionEnd();
    const bool reverse = editor.GetAnchor() > editor.GetCurrentPos();
    editor.BeginUndoAction();
    if ((block || line.empty()) && !opening.empty()) {
        const int start = first == last ? editor.GetLineIndentPosition(editor.GetCurrentLine()) : first;
        const int end = first == last ? editor.GetLineEndPosition(editor.GetCurrentLine()) : last;
        const auto text = editor.GetTextRange(start, end);
        if (text.StartsWith(opening) && text.EndsWith(closing)
            && text.size() >= opening.size() + closing.size()) {
            const auto inner = text.Mid(opening.size(), text.size() - opening.size() - closing.size());
            Replace(editor, start, end, inner);
            const int finish = start + ByteCount(inner);
            editor.SetSelection(reverse ? finish : start, reverse ? start : finish);
        } else {
            Replace(editor, end, end, closing);
            Replace(editor, start, start, opening);
            const int finish = end + ByteCount(opening) + ByteCount(closing);
            editor.SetSelection(reverse ? finish : start, reverse ? start : finish);
        }
    } else {
        const int firstLine = editor.LineFromPosition(first);
        int lastLine = editor.LineFromPosition(last);
        if (lastLine > firstLine && editor.PositionFromLine(lastLine) == last)
            --lastLine;
        const int markerLength = ByteCount(line);
        const wxString marker = line.EndsWith(" ") ? line : line + " ";
        bool remove = true;
        for (int row = firstLine; row <= lastLine; ++row) {
            const int pos = editor.GetLineIndentPosition(row);
            if (editor.GetTextRange(pos, editor.GetLineEndPosition(row)).StartsWith(line))
                continue;
            if (pos != editor.GetLineEndPosition(row) || firstLine == lastLine) {
                remove = false;
                break;
            }
        }
        for (int row = lastLine; row >= firstLine; --row) {
            const int pos = editor.GetLineIndentPosition(row);
            const int end = editor.GetLineEndPosition(row);
            if (remove) {
                const auto text = editor.GetTextRange(pos, end);
                if (text.StartsWith(line))
                    Replace(editor, pos, pos + (text.StartsWith(marker) ? ByteCount(marker) : markerLength), {});
            } else if (pos != end || firstLine == lastLine) {
                Replace(editor, pos, pos, marker);
            }
        }
        if (first != last) {
            const int start = editor.PositionFromLine(firstLine);
            const int end = editor.GetLineEndPosition(lastLine);
            editor.SetSelection(reverse ? end : start, reverse ? start : end);
        }
    }
    editor.EndUndoAction();
}

void SelectNextOccurrence(Editor& editor)
{
    const int main = editor.GetMainSelection();
    const int first = editor.GetSelectionNStart(main);
    const int last = editor.GetSelectionNEnd(main);
    if (first == last) {
        const int start = editor.WordStartPosition(first, true);
        const int end = editor.WordEndPosition(first, true);
        if (start != end)
            editor.SetSelection(start, end);
        return;
    }
    if (editor.GetSelections() >= 1024)
        return;
    const wxString term = editor.GetTextRange(first, last);
    const auto add = [&](int from, int to) {
        while (from < to) {
            int end = 0;
            const int start = editor.FindText(from, to, term, wxSTC_FIND_MATCHCASE, &end);
            if (start < 0)
                return false;
            bool overlap = false;
            for (int i = 0; i < editor.GetSelections(); ++i) {
                if (start < editor.GetSelectionNEnd(i) && editor.GetSelectionNStart(i) < end) {
                    overlap = true;
                    break;
                }
            }
            if (!overlap) {
                editor.AddSelection(end, start);
                editor.SetMainSelection(editor.GetSelections() - 1);
                editor.EnsureCaretVisible();
                return true;
            }
            from = editor.PositionAfter(start);
        }
        return false;
    };
    if (!add(last, editor.GetLength()))
        add(0, first);
}

std::optional<RegexHit> FindRegexStep(Editor& editor, const wxString& pattern, int flags,
                                     int position, bool forward, wxString& error)
{
    auto expression = CompileRegex(pattern, flags);
    const int origin = editor.LineFromPosition(position);
    const int finalLine = editor.GetLineCount() - 1;
    const int edge = forward ? finalLine : 0;
    const int direction = forward ? 1 : -1;
    const auto scan = [&](int first, int last, bool fromCaret) -> std::optional<RegexHit> {
        for (int line = first; line != last + direction && expression.Error().empty(); line += direction) {
            const int start = editor.PositionFromLine(line);
            const auto text = PointAtLine(editor, line, start);
            expression.SetLine(text);
            const auto offset = fromCaret && line == origin
                ? static_cast<std::size_t>(std::clamp(position - start, 0, static_cast<int>(text.size())))
                : forward ? 0u : text.size();
            auto match = forward ? expression.Next(offset) : expression.Previous(offset);
            if (match)
                return MakeHit(start, *match);
        }
        return std::nullopt;
    };
    auto found = scan(origin, edge, true);
    if (!found && expression.Error().empty())
        found = scan(forward ? 0 : finalLine, origin, false);
    if (!expression.Error().empty())
        error = wxString::FromUTF8(expression.Error().c_str());
    return found;
}

std::optional<RegexHit> FindRegexSelection(Editor& editor, const wxString& pattern, int flags,
                                          int start, int end, const wxString& replacement, wxString& error)
{
    const int line = editor.LineFromPosition(start);
    const int lineStart = editor.PositionFromLine(line);
    auto expression = CompileRegex(pattern, flags);
    expression.SetLine(PointAtLine(editor, line, lineStart));
    const auto match = expression.Next(static_cast<std::size_t>(start - lineStart));
    if (!expression.Error().empty())
        error = wxString::FromUTF8(expression.Error().c_str());
    if (!match || lineStart + static_cast<int>(match->start) != start
        || lineStart + static_cast<int>(match->end) != end)
        return std::nullopt;
    return MakeHit(lineStart, *match, ReplaceWith(expression, replacement));
}

std::vector<RegexHit> FindRegexHits(Editor& editor, const wxString& pattern, int flags,
                                   const wxString& replacement, wxString& error)
{
    std::vector<RegexHit> hits;
    auto expression = CompileRegex(pattern, flags);
    constexpr std::size_t maxHits = 100000;
    constexpr std::size_t maxReplacementBytes = 32 * 1024 * 1024;
    std::size_t replacementBytes = 0;
    const auto utf8 = replacement.utf8_str();
    const std::string_view format(utf8.data() ? utf8.data() : "", utf8.length());
    for (int line = 0; line < editor.GetLineCount() && expression.Error().empty(); ++line) {
        const int start = editor.PositionFromLine(line);
        const auto text = PointAtLine(editor, line, start);
        expression.SetLine(text);
        for (std::size_t from = 0; from <= text.size();) {
            const auto match = expression.Next(from);
            if (!match)
                break;
            const auto expanded = expression.Expand(format);
            if (hits.size() == maxHits || expanded.size() > maxReplacementBytes - replacementBytes) {
                error = "Replace All reached its work limit. Narrow the pattern.";
                return {};
            }
            replacementBytes += expanded.size();
            hits.push_back(MakeHit(start, *match, wxString::FromUTF8(expanded.data(), expanded.size())));
            from = expression.Advance(*match);
        }
    }
    if (!expression.Error().empty()) {
        error = wxString::FromUTF8(expression.Error().c_str());
        return {};
    }
    return hits;
}

}  // namespace edlite
