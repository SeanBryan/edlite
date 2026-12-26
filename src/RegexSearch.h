// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace edlite {

struct RegexMatch {
    std::size_t start;
    std::size_t end;
};

class RegexSearch {
public:
    RegexSearch(std::string_view pattern, bool matchCase, bool wholeWord);
    ~RegexSearch();

    // The subject stays valid and unchanged until the next call to SetLine.
    void SetLine(std::string_view text);
    std::optional<RegexMatch> Next(std::size_t from);
    std::optional<RegexMatch> Previous(std::size_t before);
    std::size_t Advance(RegexMatch match) const;
    // Uses the captures from the last successful call to Next.
    std::string Expand(std::string_view replacement) const;
    const std::string& Error() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

std::string RegexLibraryVersion();

}  // namespace edlite
