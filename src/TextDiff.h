// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <cstddef>
#include <string_view>
#include <vector>

namespace edlite {

inline constexpr std::size_t diffByteLimit = 2 * 1024 * 1024;
inline constexpr std::size_t diffLineLimit = 200000;

struct DiffLine {
    std::string_view text;
    bool terminated;

    bool operator==(const DiffLine& other) const
    {
        return terminated == other.terminated && text == other.text;
    }
};

struct DiffHunk {
    int beforeStart;
    int beforeCount;
    int afterStart;
    int afterCount;
};

struct TextDiff {
    std::vector<DiffHunk> hunks;
    int beforeLines = 0;
    int afterLines = 0;
    bool available = false;
    bool limited = false;
};

// Views refer to the input bytes. Scanning stops after the line limit plus one.
std::vector<DiffLine> SplitDiffLines(std::string_view text);

// Hunks describe changed spans using zero-based line numbers on both sides.
// CRLF, LF, and CR are equivalent. A missing final newline is a change.
TextDiff CompareText(std::string_view before, std::string_view after, const std::atomic<bool>& cancel);

}  // namespace edlite
