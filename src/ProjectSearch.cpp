// SPDX-License-Identifier: GPL-3.0-only

#include "ProjectSearch.h"

#include "FileStorage.h"

#include <algorithm>
#include <array>
#include <bitset>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#ifdef __WXMSW__
#include <wx/msw/wrapwin.h>
#endif

namespace edlite {
namespace {

namespace fs = std::filesystem;
constexpr std::size_t maxEntries = 40000;
constexpr std::size_t maxGitEntries = 125000;
constexpr std::uintmax_t maxIgnoreSize = 64 * 1024;
constexpr std::uintmax_t maxIgnoreBytes = 4 * 1024 * 1024;
constexpr std::uintmax_t maxGitBytes = 32 * 1024 * 1024;
constexpr std::size_t maxIgnoreRules = 4096;
constexpr std::size_t maxIgnoreWork = 128 * 1024 * 1024;
constexpr std::size_t maxPatternSize = 512;
constexpr std::size_t maxRelativePath = 4096;
constexpr int maxDepth = 48;

bool SkipDirectory(const fs::path& name)
{
    return name == ".git" || name == ".hg" || name == ".svn" || name == ".venv"
        || name == "node_modules" || name == "__pycache__" || name == "build"
        || name == "target" || name == "dist" || name == "out";
}

wxString PathString(const fs::path& path)
{
#ifdef __WXMSW__
    return wxString(path.native());
#else
    return wxString::FromUTF8(path.native().data(), path.native().size());
#endif
}

bool IsLink(const fs::path& path, const fs::file_status& status)
{
    if (fs::is_symlink(status))
        return true;
#ifdef __WXMSW__
    // Directory junctions are reparse points even when reported as directories.
    const auto attributes = ::GetFileAttributesW(path.c_str());
    return attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
#else
    (void)path;
    return false;
#endif
}

std::optional<fs::path> ProjectFolder(const wxString& root, wxString& message)
{
    const auto pathBytes = root.utf8_str();
    if (!pathBytes.data() || !pathBytes.length()) {
        message = "Select a project folder first.";
        return {};
    }
    std::error_code error;
    const auto directory = fs::canonical(fs::u8path(pathBytes.data(), pathBytes.data() + pathBytes.length()), error);
    if (error || !fs::is_directory(directory, error)) {
        message = "Could not read the project folder.";
        return {};
    }
    return directory;
}

enum class Atom { Literal, One, Star, Tree, Directories, Class };

struct GlobToken {
    Atom type;
    std::size_t value = 0;
};

struct IgnoreRule {
    bool include = false;
    bool directoriesOnly = false;
    bool anchored = false;
    std::string literal;
    std::vector<GlobToken> tokens;
    std::vector<std::bitset<256>> classes;

    bool Matches(std::string_view path, bool directory) const
    {
        if (directoriesOnly && !directory)
            return false;
        if (!anchored) {
            const auto slash = path.rfind('/');
            if (slash != path.npos)
                path.remove_prefix(slash + 1);
        }
        if (tokens.empty())
            return path == literal;

        // Match from the right. Each pass computes which suffixes match the
        // remaining tokens, so wildcard patterns cannot trigger backtracking.
        std::array<bool, maxRelativePath + 1> rest{};
        std::array<bool, maxRelativePath + 1> next{};
        rest[path.size()] = true;
        for (auto token = tokens.rbegin(); token != tokens.rend(); ++token) {
            bool slashEnd = false;
            next[path.size()] = rest[path.size()] && (token->type == Atom::Star
                || token->type == Atom::Tree || token->type == Atom::Directories);
            for (std::size_t i = path.size(); i-- > 0;) {
                const auto byte = static_cast<unsigned char>(path[i]);
                switch (token->type) {
                case Atom::Literal:
                    next[i] = byte == token->value && rest[i + 1];
                    break;
                case Atom::One:
                    next[i] = byte != '/' && rest[i + 1];
                    break;
                case Atom::Star:
                    next[i] = rest[i] || (byte != '/' && next[i + 1]);
                    break;
                case Atom::Tree:
                    next[i] = rest[i] || next[i + 1];
                    break;
                case Atom::Directories:
                    slashEnd = slashEnd || (byte == '/' && rest[i + 1]);
                    next[i] = rest[i] || slashEnd;
                    break;
                case Atom::Class:
                    next[i] = byte != '/' && classes[token->value][byte] && rest[i + 1];
                    break;
                }
            }
            // Transfer only the initialized suffix slots for this candidate.
            std::copy_n(next.begin(), path.size() + 1, rest.begin());
        }
        return rest[0];
    }
};

bool EscapedAt(std::string_view pattern, std::size_t position)
{
    std::size_t backslashes = 0;
    while (position && pattern[--position] == '\\')
        ++backslashes;
    return backslashes % 2 != 0;
}

bool AddNamedClass(std::string_view name, std::bitset<256>& members)
{
    const std::string_view names[] = {"alnum", "alpha", "blank", "cntrl", "digit", "graph",
        "lower", "print", "punct", "space", "upper", "xdigit"};
    const auto found = std::find(std::begin(names), std::end(names), name);
    if (found == std::end(names))
        return false;
    for (unsigned c = 0; c < 128; ++c) {
        const bool lower = c >= 'a' && c <= 'z';
        const bool upper = c >= 'A' && c <= 'Z';
        const bool digit = c >= '0' && c <= '9';
        const bool graphic = c > ' ' && c < 127;
        const bool alnum = lower || upper || digit;
        const bool accepts[] = {alnum, lower || upper, c == ' ' || c == '\t', c < ' ' || c == 127,
            digit, graphic, lower, graphic || c == ' ', graphic && !alnum,
            (c >= '\t' && c <= '\r') || c == ' ', upper,
            digit || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')};
        if (accepts[found - std::begin(names)])
            members.set(c);
    }
    return true;
}

// Consume a Git wildcard bracket expression, including byte ranges.
bool AddClass(std::string_view pattern, std::size_t& at, IgnoreRule& rule)
{
    auto i = at + 1;
    const bool inverted = i < pattern.size() && (pattern[i] == '!' || pattern[i] == '^');
    if (inverted)
        ++i;
    std::bitset<256> members;
    bool first = true;
    while (i < pattern.size() && (first || pattern[i] != ']')) {
        first = false;
        if (pattern.substr(i, 2) == "[:") {
            const auto end = pattern.find(":]", i + 2);
            if (end == pattern.npos || !AddNamedClass(pattern.substr(i + 2, end - i - 2), members))
                return false;
            i = end + 2;
            continue;
        }
        if (pattern[i] == '\\' && i + 1 < pattern.size())
            ++i;
        const auto start = static_cast<unsigned char>(pattern[i++]);
        if (i + 1 < pattern.size() && pattern[i] == '-' && pattern[i + 1] != ']') {
            ++i;
            if (pattern[i] == '\\' && i + 1 < pattern.size())
                ++i;
            const auto end = static_cast<unsigned char>(pattern[i++]);
            if (end < start)
                return false;
            for (unsigned byte = start; byte <= end; ++byte)
                members.set(byte);
        } else {
            members.set(start);
        }
    }
    if (i == pattern.size() || first)
        return false;
    if (inverted)
        members.flip();
    rule.tokens.push_back({Atom::Class, rule.classes.size()});
    rule.classes.push_back(members);
    at = i;
    return true;
}

std::optional<IgnoreRule> ParseIgnoreRule(std::string_view pattern)
{
    while (!pattern.empty() && pattern.back() == ' ' && !EscapedAt(pattern, pattern.size() - 1))
        pattern.remove_suffix(1);
    if (pattern.empty() || pattern.front() == '#' || pattern.size() > maxPatternSize)
        return {};
    IgnoreRule rule;
    rule.include = pattern.front() == '!';
    if (rule.include)
        pattern.remove_prefix(1);
    if (pattern.empty())
        return {};
    rule.directoriesOnly = pattern.back() == '/' && !EscapedAt(pattern, pattern.size() - 1);
    if (rule.directoriesOnly)
        pattern.remove_suffix(1);
    rule.anchored = pattern.find('/') != pattern.npos;
    if (!pattern.empty() && pattern.front() == '/')
        pattern.remove_prefix(1);
    if (pattern.empty())
        return {};

    bool wildcard = false;
    for (std::size_t i = 0; i < pattern.size(); ++i) {
        const auto ch = pattern[i];
        if (ch == '*') {
            const auto first = i;
            while (i + 1 < pattern.size() && pattern[i + 1] == '*')
                ++i;
            const bool recursive = i > first && (first == 0 || pattern[first - 1] == '/')
                && (i + 1 == pattern.size() || pattern[i + 1] == '/');
            if (recursive && i + 1 < pattern.size()) {
                rule.tokens.push_back({Atom::Directories});
                ++i;
            } else {
                rule.tokens.push_back({recursive ? Atom::Tree : Atom::Star});
            }
            wildcard = true;
        } else if (ch == '?') {
            rule.tokens.push_back({Atom::One});
            wildcard = true;
        } else if (ch == '[') {
            if (!AddClass(pattern, i, rule))
                return {};
            wildcard = true;
        } else {
            if (ch == '\\' && ++i == pattern.size())
                return {};
            rule.literal += pattern[i];
            rule.tokens.push_back({Atom::Literal, static_cast<unsigned char>(pattern[i])});
        }
    }
    if (!wildcard)
        rule.tokens.clear();
    return rule;
}

struct IgnoreScope {
    std::string prefix;
    std::vector<IgnoreRule> rules;
};

class IgnoreRules {
public:
    void Enter(const fs::path& folder, std::string prefix)
    {
        scopes_.push_back({std::move(prefix), {}});
        if (bytes_ >= maxIgnoreBytes || count_ >= maxIgnoreRules) {
            limited_ = true;
            return;
        }
        const auto path = folder / ".gitignore";
        std::error_code error;
        const auto status = fs::symlink_status(path, error);
        if (error || !fs::is_regular_file(status) || IsLink(path, status))
            return;
        const auto size = fs::file_size(path, error);
        if (error)
            return;
        const auto cap = std::min(maxIgnoreSize, maxIgnoreBytes - bytes_);
        if (size > cap) {
            limited_ = true;
            return;
        }
        bytes_ += size;
        TextFile file;
        wxString message;
        if (!ReadTextFile(PathString(path), file, message, {}, size, false))
            return;
        std::string_view lines(file.utf8);
        while (!lines.empty()) {
            if (count_ >= maxIgnoreRules) {
                limited_ = true;
                break;
            }
            const auto end = lines.find('\n');
            auto line = lines.substr(0, end);
            if (!line.empty() && line.back() == '\r')
                line.remove_suffix(1);
            if (auto rule = ParseIgnoreRule(line)) {
                scopes_.back().rules.push_back(std::move(*rule));
                ++count_;
            }
            if (end == lines.npos)
                break;
            lines.remove_prefix(end + 1);
        }
    }

    void KeepDepth(std::size_t depth)
    {
        scopes_.resize(depth + 1);
    }

    std::optional<bool> Ignored(std::string_view path, bool directory, const std::atomic<bool>& cancel)
    {
        // Lines closer to the file take precedence, and the last line wins.
        for (auto scope = scopes_.rbegin(); scope != scopes_.rend(); ++scope) {
            const auto relative = path.substr(scope->prefix.size());
            for (auto rule = scope->rules.rbegin(); rule != scope->rules.rend(); ++rule) {
                if (cancel.load(std::memory_order_relaxed))
                    return {};
                const auto work = relative.size() * std::max<std::size_t>(1, rule->tokens.size());
                if (work > maxIgnoreWork - work_) {
                    limited_ = true;
                    return {};
                }
                work_ += work;
                if (rule->Matches(relative, directory))
                    return !rule->include;
            }
        }
        return false;
    }

    bool Limited() const { return limited_; }

private:
    std::vector<IgnoreScope> scopes_;
    std::uintmax_t bytes_ = 0;
    std::size_t count_ = 0;
    std::size_t work_ = 0;
    bool limited_ = false;
};

template <typename Visitor>
void WalkProject(const fs::path& directory, const std::atomic<bool>& cancel,
                 wxString& message, bool& limited, Visitor visit)
{
    if (cancel.load(std::memory_order_relaxed))
        return;
    std::error_code error;
    fs::recursive_directory_iterator entry(directory, fs::directory_options::skip_permission_denied, error);
    const fs::recursive_directory_iterator end;
    if (error) {
        message = "Could not read the project folder.";
        return;
    }
    IgnoreRules rules;
    rules.Enter(directory, {});
    std::size_t entries = 0;
    for (; entry != end && !cancel.load(std::memory_order_relaxed); entry.increment(error)) {
        if (++entries > maxEntries) {
            limited = true;
            break;
        }
        const auto path = entry->path();
        std::error_code pathError;
        const auto status = entry->symlink_status(pathError);
        if (pathError || IsLink(path, status)) {
            entry.disable_recursion_pending();
            continue;
        }
        rules.KeepDepth(static_cast<std::size_t>(entry.depth()));
        const auto encoded = path.lexically_relative(directory).generic_u8string();
        const std::string relative(reinterpret_cast<const char*>(encoded.data()), encoded.size());
        if (relative.empty() || relative.size() > maxRelativePath) {
            entry.disable_recursion_pending();
            limited = true;
            continue;
        }
        const bool isDirectory = fs::is_directory(status);
        if (isDirectory && SkipDirectory(path.filename())) {
            entry.disable_recursion_pending();
            continue;
        }
        const auto ignored = rules.Ignored(relative, isDirectory, cancel);
        if (!ignored)
            break;
        if (*ignored) {
            entry.disable_recursion_pending();
            continue;
        }
        if (isDirectory) {
            if (entry.depth() >= maxDepth) {
                entry.disable_recursion_pending();
                limited = true;
            } else {
                rules.Enter(path, relative + '/');
            }
        } else if (fs::is_regular_file(status) && !visit(*entry, relative)) {
            break;
        }
    }
    limited = limited || rules.Limited();
    if (error && !cancel.load(std::memory_order_relaxed)) {
        message = "Could not finish reading the project folder.";
        limited = true;
    }
}

struct GitEntry {
    std::uint32_t mode = 0;
    std::uint32_t size = 0;
    std::uint32_t modSeconds = 0;
    std::uint32_t modNanos = 0;
    std::uint32_t changeSeconds = 0;
    std::uint32_t changeNanos = 0;
    bool unmerged = false;
    bool intentToAdd = false;
    std::string objectId;
};

using GitIndex = std::map<std::string, GitEntry>;

std::uint32_t BigEndian(std::string_view bytes, std::size_t position, unsigned width = 4)
{
    std::uint32_t result = 0;
    for (unsigned i = 0; i < width; ++i)
        result = (result << 8) | static_cast<unsigned char>(bytes[position + i]);
    return result;
}

bool SafeGitPath(std::string_view path)
{
    if (path.empty() || path.size() > maxRelativePath)
        return false;
    while (!path.empty()) {
        const auto slash = path.find('/');
        const auto part = path.substr(0, slash);
        if (part.empty() || part == "." || part == ".." || part == ".git")
            return false;
#ifdef __WXMSW__
        if (part.find_first_of("\\:") != part.npos)
            return false;
#endif
        if (slash == path.npos)
            return true;
        path.remove_prefix(slash + 1);
    }
    return false;
}

std::optional<GitIndex> ReadIndexEntries(std::string_view bytes, std::size_t objectIdSize,
                                        const std::atomic<bool>& cancel,
                                        std::optional<std::string_view> wanted)
{
    if (bytes.size() < 12 + objectIdSize || bytes.substr(0, 4) != "DIRC")
        return {};
    const auto version = BigEndian(bytes, 4);
    const auto count = BigEndian(bytes, 8);
    if (version < 2 || version > 4 || count > maxGitEntries)
        return {};
    bytes.remove_suffix(objectIdSize);
    std::size_t at = 12;
    const auto header = 42 + objectIdSize;
    std::string previous;
    GitIndex entries;
    for (std::uint32_t n = 0; n < count; ++n) {
        if (cancel.load(std::memory_order_relaxed) || bytes.size() - at < header)
            return {};
        const auto first = at;
        const auto flags = BigEndian(bytes, at + 40 + objectIdSize, 2);
        at += header;
        std::uint32_t extended = 0;
        if (flags & 0x4000) {
            if (version < 3 || bytes.size() - at < 2)
                return {};
            extended = BigEndian(bytes, at, 2);
            at += 2;
        }
        if (version == 4) {
            std::size_t remove = 0;
            unsigned byte = 0;
            do {
                if (at == bytes.size() || remove >= maxRelativePath)
                    return {};
                byte = static_cast<unsigned char>(bytes[at++]);
                remove = (remove << 7) + (byte & 0x7f) + (byte & 0x80 ? 1 : 0);
            } while (byte & 0x80);
            if (remove > previous.size())
                return {};
            previous.resize(previous.size() - remove);
        } else {
            previous.clear();
        }
        const auto bound = std::min(maxRelativePath - previous.size() + 1, bytes.size() - at);
        const auto length = bytes.substr(at, bound).find('\0');
        if (length == bytes.npos)
            return {};
        previous.append(bytes.substr(at, length));
        if (!SafeGitPath(previous) || (flags & 0xfff) != std::min<std::size_t>(previous.size(), 0xfff))
            return {};
        at += length + 1;
        if (version < 4) {
            const auto padding = (8 - (at - first) % 8) % 8;
            if (bytes.size() - at < padding || bytes.substr(at, padding).find_first_not_of('\0') != bytes.npos)
                return {};
            at += padding;
        }
        const auto mode = BigEndian(bytes, first + 24);
        if ((mode & 0170000) != 0100000 && (mode & 0170000) != 0120000 && (mode & 0170000) != 0160000)
            return {};
        if (wanted && previous != *wanted)
            continue;
        const bool conflict = (flags & 0x3000) != 0;
        const auto found = entries.emplace(previous, GitEntry{mode, BigEndian(bytes, first + 36),
            BigEndian(bytes, first + 8), BigEndian(bytes, first + 12),
            BigEndian(bytes, first), BigEndian(bytes, first + 4), conflict, (extended & 0x2000) != 0,
            std::string(bytes.substr(first + 40, objectIdSize))});
        found.first->second.unmerged = found.first->second.unmerged || conflict;
    }
    while (at < bytes.size()) {
        if (bytes.size() - at < 8 || bytes[at] < 'A' || bytes[at] > 'Z')
            return {}; // Split and sparse index extensions need Git's full reader.
        const auto length = BigEndian(bytes, at + 4);
        at += 8;
        if (length > bytes.size() - at)
            return {};
        at += length;
    }
    return entries;
}

std::optional<GitIndex> LoadGitIndex(const fs::path& metadata, wxString& error,
                                     const std::atomic<bool>& cancel,
                                     std::optional<std::string_view> wanted = {})
{
    std::string bytes;
    FileRevision snapshot;
    if (!ReadLocalFileBytes(PathString(metadata / "index"), bytes, snapshot, error, maxGitBytes))
        return {};
    auto index = ReadIndexEntries(bytes, 20, cancel, wanted);
    if (!index && !cancel.load(std::memory_order_relaxed))
        index = ReadIndexEntries(bytes, 32, cancel, wanted);
    if (!index && !cancel.load(std::memory_order_relaxed))
        error = "This Git index format is unavailable.";
    return index;
}

bool UntrackedPathIgnored(const fs::path& root, const fs::path& relative, const std::atomic<bool>& cancel)
{
    IgnoreRules rules;
    auto directory = root;
    std::string name;
    for (auto part = relative.begin(); part != relative.end(); ++part) {
        rules.Enter(directory, name);
        const auto encoded = part->generic_u8string();
        name.append(reinterpret_cast<const char*>(encoded.data()), encoded.size());
        const bool subdirectory = std::next(part) != relative.end();
        if (rules.Ignored(name, subdirectory, cancel).value_or(true))
            return true;
        name += '/';
        directory /= *part;
    }
    return false;
}

bool WorktreeStatChanged(const GitEntry& entry, const FileRevision& revision)
{
#ifdef __WXMSW__
    constexpr std::int64_t unixEpoch = 116444736000000000LL;
    constexpr std::int64_t ticksPerSecond = 10000000;
    if (revision.modified < unixEpoch)
        return true;
    const auto ticks = revision.modified - unixEpoch;
    const auto seconds = static_cast<std::uint32_t>(ticks / ticksPerSecond);
    const auto nanos = static_cast<std::uint32_t>((ticks % ticksPerSecond) * 100);
#else
    const auto seconds = static_cast<std::uint32_t>(revision.modified);
    const auto nanos = static_cast<std::uint32_t>(revision.modifiedFraction);
    if (static_cast<std::uint32_t>(revision.changed) != entry.changeSeconds
        || static_cast<std::uint32_t>(revision.changedFraction) != entry.changeNanos)
        return true;
#endif
    return revision.size != entry.size || seconds != entry.modSeconds || nanos != entry.modNanos;
}

}  // namespace

ProjectResults ListProjectFiles(const wxString& root, const std::atomic<bool>& cancel)
{
    ProjectResults results;
    const auto directory = ProjectFolder(root, results.error);
    if (!directory)
        return results;

    WalkProject(*directory, cancel, results.error, results.limited,
        [&](const fs::directory_entry& entry, const std::string& relative) {
        const auto label = wxString::FromUTF8(relative.data(), relative.size());
        const auto path = PathString(entry.path());
        if (!label.empty() && !path.empty())
            results.matches.push_back({path, label});
        if (results.matches.size() >= maxEntries) {
            results.limited = true;
            return false;
        }
        return true;
    });
    if (!results.matches.empty() && !results.error.empty())
        results.error.clear();
    std::sort(results.matches.begin(), results.matches.end(), [](const auto& left, const auto& right) {
        return left.path < right.path;
    });
    return results;
}

ProjectGitStatus ReadProjectGitStatus(const wxString& root, const std::atomic<bool>& cancel)
{
    ProjectGitStatus status;
    const auto directory = ProjectFolder(root, status.error);
    if (!directory || cancel.load(std::memory_order_relaxed))
        return status;
    const auto metadata = *directory / ".git";
    std::error_code error;
    const auto flags = fs::symlink_status(metadata, error);
    if (error || !fs::is_directory(flags) || IsLink(metadata, flags))
        return status;
    const auto index = LoadGitIndex(metadata, status.error, cancel);
    if (!index)
        return status;
    status.available = true;
    WalkProject(*directory, cancel, status.error, status.limited,
        [&](const fs::directory_entry& entry, const std::string& relative) {
        const auto absolute = PathString(entry.path());
        if (absolute.empty())
            return true;
        const auto tracked = index->find(relative);
        if (tracked == index->end()) {
            status.labels.emplace(absolute, "?");
        } else if (tracked->second.unmerged) {
            status.labels.emplace(absolute, "U");
        } else if (tracked->second.intentToAdd) {
            status.labels.emplace(absolute, "A");
        } else {
            FileRevision current;
            wxString message;
            if (InspectFile(absolute, current, message) && current.exists
                && current.targetPath == absolute && WorktreeStatChanged(tracked->second, current))
                status.labels.emplace(absolute, "~");
        }
        return true;
    });
    return status;
}

GitIndexFile ReadGitIndexFile(const wxString& root, const wxString& file,
                              const std::atomic<bool>& cancel)
{
    GitIndexFile result;
    const auto project = ProjectFolder(root, result.error);
    const auto bytes = file.utf8_str();
    if (!project || !bytes.data() || !bytes.length())
        return result;
    std::error_code error;
    const auto requested = fs::u8path(bytes.data(), bytes.data() + bytes.length()).lexically_normal();
    const auto scoped = requested.lexically_relative(*project).generic_u8string();
    if (!requested.is_absolute() || !SafeGitPath({reinterpret_cast<const char*>(scoped.data()), scoped.size()}))
        return result;
    const auto canonical = fs::weakly_canonical(requested, error);
    if (error || canonical != requested) {
        result.error = "Git line markers require an unlinked file inside the project.";
        return result;
    }
    for (auto current = requested.parent_path(); !cancel.load(std::memory_order_relaxed); current = current.parent_path()) {
        const auto metadata = current / ".git";
        const auto flags = fs::symlink_status(metadata, error);
        if (!error && fs::exists(flags)) {
            if (!fs::is_directory(flags) || IsLink(metadata, flags)) {
                result.error = "Git line markers require a local .git directory.";
                return result;
            }
            const auto relative = requested.lexically_relative(current);
            const auto encoded = relative.generic_u8string();
            const std::string path(reinterpret_cast<const char*>(encoded.data()), encoded.size());
            result.directory = PathString(metadata);
            const auto indexStatus = fs::symlink_status(metadata / "index", error);
            const bool missing = error == std::errc::no_such_file_or_directory || (!error && !fs::exists(indexStatus));
            const auto index = missing ? std::optional<GitIndex>(std::in_place)
                                       : LoadGitIndex(metadata, result.error, cancel, path);
            if (!index)
                return result;
            const auto found = index->find(path);
            if (found == index->end()) {
                if (UntrackedPathIgnored(current, relative, cancel))
                    return {};
            } else if (!found->second.intentToAdd) {
                if (found->second.unmerged)
                    result.error = "Git line markers are unavailable for an unresolved conflict.";
                else if ((found->second.mode & 0170000) == 0100000)
                    result.objectId = found->second.objectId;
                else
                    result.error = "Git line markers require a regular file.";
            }
            return result;
        }
        if (current == *project)
            break;
    }
    return result;
}

}  // namespace edlite
