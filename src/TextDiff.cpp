// SPDX-License-Identifier: GPL-3.0-only

#include "TextDiff.h"

#include <algorithm>
#include <array>
#include <optional>

namespace edlite {
namespace {

constexpr int editLimit = 384;

bool Cancelled(const std::atomic<bool>& cancel)
{
    return cancel.load(std::memory_order_relaxed);
}

enum class Edit { Match, Insert, Delete };

// Myers' shortest edit script. Limit the search depth and matching work, then
// group the changed span when a file has too many edits for a fast exact diff.
std::optional<std::vector<Edit>> FindEdits(const std::vector<DiffLine>& before,
                                          const std::vector<DiffLine>& after, int begin, int oldLines,
                                          int newLines, const std::atomic<bool>& cancel)
{
    constexpr int center = editLimit + 1;
    using Frontier = std::array<int, 2 * editLimit + 3>;
    struct Position { int x; int y; };
    const auto previousDiagonal = [](const Frontier& frontier, int diagonal, int distance) {
        if (diagonal == -distance || (diagonal != distance
            && frontier[center + diagonal - 1] < frontier[center + diagonal + 1]))
            return diagonal + 1;
        return diagonal - 1;
    };

    Frontier frontier{};
    std::vector<Frontier> history;
    std::size_t matchBudget = 4 * 1024 * 1024;
    for (int distance = 0; distance <= editLimit && !Cancelled(cancel); ++distance) {
        history.push_back(frontier);
        for (int diagonal = -distance; diagonal <= distance; diagonal += 2) {
            const int previous = previousDiagonal(frontier, diagonal, distance);
            Position point{frontier[center + previous] + (previous < diagonal), 0};
            point.y = point.x - diagonal;
            while (point.x < oldLines && point.y < newLines
                   && before[begin + point.x] == after[begin + point.y]) {
                if (matchBudget-- == 0)
                    return {};
                ++point.x;
                ++point.y;
            }
            frontier[center + diagonal] = point.x;
            if (point.x != oldLines || point.y != newLines)
                continue;

            std::vector<Edit> edits;
            for (int step = distance; step > 0; --step) {
                const auto& saved = history[step];
                const int prior = previousDiagonal(saved, point.x - point.y, step);
                const Position stop{saved[center + prior], saved[center + prior] - prior};
                while (point.x > stop.x && point.y > stop.y) {
                    edits.push_back(Edit::Match);
                    --point.x;
                    --point.y;
                }
                if (point.x == stop.x) {
                    edits.push_back(Edit::Insert);
                    --point.y;
                } else {
                    edits.push_back(Edit::Delete);
                    --point.x;
                }
            }
            edits.insert(edits.end(), point.x, Edit::Match);
            std::reverse(edits.begin(), edits.end());
            return edits;
        }
    }
    return {};
}

}  // namespace

std::vector<DiffLine> SplitDiffLines(std::string_view text)
{
    std::vector<DiffLine> lines;
    while (!text.empty() && lines.size() <= diffLineLimit) {
        const auto end = text.find_first_of("\r\n");
        lines.push_back({text.substr(0, end), end != std::string_view::npos});
        if (end == std::string_view::npos)
            break;
        const auto length = text.substr(end, 2) == "\r\n" ? 2 : 1;
        text.remove_prefix(end + length);
    }
    return lines;
}

TextDiff CompareText(std::string_view original, std::string_view current, const std::atomic<bool>& cancel)
{
    if (Cancelled(cancel) || original.size() > diffByteLimit || current.size() > diffByteLimit)
        return {};

    const auto before = SplitDiffLines(original);
    const auto after = SplitDiffLines(current);
    if (before.size() > diffLineLimit || after.size() > diffLineLimit || Cancelled(cancel))
        return {};

    TextDiff result;
    result.beforeLines = static_cast<int>(before.size());
    result.afterLines = static_cast<int>(after.size());
    result.available = true;
    int oldEnd = result.beforeLines;
    int newEnd = result.afterLines;
    int begin = 0;
    while (begin < std::min(oldEnd, newEnd) && before[begin] == after[begin])
        ++begin;
    while (oldEnd > begin && newEnd > begin && before[oldEnd - 1] == after[newEnd - 1]) {
        --oldEnd;
        --newEnd;
    }
    if (Cancelled(cancel))
        return {};

    const int removed = oldEnd - begin;
    const int inserted = newEnd - begin;
    if (!removed || !inserted) {
        if (removed || inserted)
            result.hunks.push_back({begin, removed, begin, inserted});
        return result;
    }

    const auto edits = FindEdits(before, after, begin, removed, inserted, cancel);
    if (Cancelled(cancel))
        return {};
    if (!edits) {
        result.hunks.push_back({begin, removed, begin, inserted});
        result.limited = true;
        return result;
    }

    int oldLine = begin;
    int newLine = begin;
    int deletes = 0;
    int inserts = 0;
    const auto addHunk = [&] {
        if (deletes || inserts)
            result.hunks.push_back({oldLine, deletes, newLine, inserts});
    };
    for (const auto edit : *edits) {
        if (edit == Edit::Match) {
            addHunk();
            oldLine += deletes + 1;
            newLine += inserts + 1;
            deletes = inserts = 0;
        } else if (edit == Edit::Insert) {
            ++inserts;
        } else {
            ++deletes;
        }
    }
    addHunk();
    return result;
}

}  // namespace edlite
