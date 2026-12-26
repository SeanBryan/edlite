// SPDX-License-Identifier: GPL-3.0-only

#include "RegexSearch.h"

#include <algorithm>
#include <cstdint>

#define PCRE2_CODE_UNIT_WIDTH 8
#include <pcre2.h>

namespace edlite {
namespace {

PCRE2_SPTR Bytes(std::string_view text)
{
    return reinterpret_cast<PCRE2_SPTR>(text.data() ? text.data() : "");
}

bool Continuation(char byte)
{
    return (static_cast<unsigned char>(byte) & 0xc0u) == 0x80u;
}

std::string EngineError(int code)
{
    PCRE2_UCHAR message[256]{};
    if (pcre2_get_error_message(code, message, sizeof(message)) >= 0)
        return reinterpret_cast<const char*>(message);
    return "Unknown regular-expression error";
}

}  // namespace

class RegexSearch::Impl {
public:
    std::unique_ptr<pcre2_code, decltype(&pcre2_code_free)> code{nullptr, pcre2_code_free};
    std::unique_ptr<pcre2_match_data, decltype(&pcre2_match_data_free)> data{nullptr, pcre2_match_data_free};
    std::unique_ptr<pcre2_match_context, decltype(&pcre2_match_context_free)> context{
        nullptr, pcre2_match_context_free};
    std::string_view line;
    std::string error;
    bool validated = false;
    bool hasMatch = false;
};

RegexSearch::RegexSearch(std::string_view pattern, bool matchCase, bool wholeWord)
    : impl_(std::make_unique<Impl>())
{
    const auto bounded = wholeWord ? "\\b(?:" + std::string(pattern) + ")\\b" : std::string(pattern);
    const std::uint32_t options = PCRE2_UTF | PCRE2_UCP | PCRE2_NEVER_BACKSLASH_C
        | (matchCase ? 0 : PCRE2_CASELESS);
    int error = 0;
    PCRE2_SIZE offset = 0;
    impl_->code.reset(pcre2_compile(Bytes(bounded), bounded.size(), options, &error, &offset, nullptr));
    if (!impl_->code) {
        impl_->error = "Invalid regular expression: " + EngineError(error);
        return;
    }
    impl_->data.reset(pcre2_match_data_create_from_pattern(impl_->code.get(), nullptr));
    impl_->context.reset(pcre2_match_context_create(nullptr));
    if (!impl_->data || !impl_->context) {
        impl_->error = "Could not initialize regular-expression search";
        return;
    }
    pcre2_set_match_limit(impl_->context.get(), 500000);
    pcre2_set_depth_limit(impl_->context.get(), 3000);
}

RegexSearch::~RegexSearch() = default;

void RegexSearch::SetLine(std::string_view text)
{
    impl_->line = text;
    impl_->validated = false;
    impl_->hasMatch = false;
}

std::optional<RegexMatch> RegexSearch::Next(std::size_t from)
{
    auto& state = *impl_;
    state.hasMatch = false;
    if (!state.error.empty() || from > state.line.size())
        return std::nullopt;
    while (from < state.line.size() && Continuation(state.line[from]))
        ++from;
    const int result = pcre2_match(state.code.get(), Bytes(state.line), state.line.size(), from,
        state.validated ? PCRE2_NO_UTF_CHECK : 0, state.data.get(), state.context.get());
    if (result == PCRE2_ERROR_NOMATCH) {
        state.validated = true;
        return std::nullopt;
    }
    if (result < 0) {
        state.error = "Regular-expression search failed: " + EngineError(result);
        return std::nullopt;
    }
    state.validated = true;
    const auto offsets = pcre2_get_ovector_pointer(state.data.get());
    if (offsets[0] > offsets[1] || offsets[1] > state.line.size()) {
        state.error = "The regular expression returned an invalid range";
        return std::nullopt;
    }
    state.hasMatch = true;
    return RegexMatch{offsets[0], offsets[1]};
}

std::optional<RegexMatch> RegexSearch::Previous(std::size_t before)
{
    const auto limit = std::min(before, impl_->line.size());
    std::optional<RegexMatch> previous;
    for (std::size_t from = 0; from <= limit;) {
        const auto match = Next(from);
        if (!match || match->start > limit)
            break;
        if (match->end <= limit)
            previous = match;
        from = Advance(*match);
    }
    return impl_->error.empty() ? previous : std::nullopt;
}

std::size_t RegexSearch::Advance(RegexMatch match) const
{
    if (match.start != match.end)
        return match.end;
    std::size_t offset = match.end + 1;
    while (offset < impl_->line.size() && Continuation(impl_->line[offset]))
        ++offset;
    return offset;
}

std::string RegexSearch::Expand(std::string_view replacement) const
{
    const auto& state = *impl_;
    if (!state.hasMatch)
        return std::string(replacement);
    const auto count = pcre2_get_ovector_count(state.data.get());
    const auto offsets = pcre2_get_ovector_pointer(state.data.get());
    std::string result;
    for (std::size_t i = 0; i < replacement.size(); ++i) {
        const char ch = replacement[i];
        if ((ch == '\\' || ch == '$') && i + 1 < replacement.size()) {
            const char next = replacement[i + 1];
            const auto group = static_cast<unsigned>(next - '0');
            if (next >= '0' && next <= '9' && group < count) {
                const auto first = offsets[group * 2];
                const auto last = offsets[group * 2 + 1];
                if (first != PCRE2_UNSET && first <= last && last <= state.line.size())
                    result += state.line.substr(first, last - first);
                ++i;
                continue;
            }
            if (next == ch)
                ++i;
        }
        result += ch;
    }
    return result;
}

const std::string& RegexSearch::Error() const { return impl_->error; }

std::string RegexLibraryVersion()
{
    PCRE2_UCHAR result[64]{};
    if (pcre2_config(PCRE2_CONFIG_VERSION, nullptr) > static_cast<int>(sizeof(result))
        || pcre2_config(PCRE2_CONFIG_VERSION, result) < 0)
        return {};
    return reinterpret_cast<const char*>(result);
}

}  // namespace edlite
