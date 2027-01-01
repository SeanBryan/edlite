// SPDX-License-Identifier: GPL-3.0-only

#include "WorkspaceSymbols.h"

#include "LanguageIntelligence.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <map>
#include <mutex>
#include <sstream>
#include <string_view>
#include <thread>
#include <unordered_set>
#include <utility>
#include <wx/tokenzr.h>

#ifdef _WIN32
#include <wx/msw/wrapwin.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wx/file.h>
#endif

namespace edlite {
namespace {

namespace fs = std::filesystem;

constexpr std::size_t MaxResults = 80;
constexpr std::size_t MaxLiveText = 128 * 1024;
constexpr std::size_t MaxIdentifier = 128;
constexpr std::size_t MaxNames = 100000;
constexpr std::size_t MaxEntries = 80000;
constexpr std::size_t MaxFiles = 25000;
constexpr std::size_t MaxFileBytes = 1024 * 1024;
constexpr std::size_t MaxScanBytes = 128 * 1024 * 1024;

std::string Utf8(const wxString& text)
{
    const auto bytes = text.utf8_str();
    return bytes ? std::string(bytes.data(), bytes.length()) : std::string{};
}

fs::path NativePath(const wxString& path)
{
#ifdef _WIN32
    return path.ToStdWstring();
#else
    return Utf8(path);
#endif
}

std::vector<fs::path> ReadRoots(const wxString& lines)
{
    wxStringTokenizer tokenizer(lines, "\r\n");
    std::vector<fs::path> roots;
    while (tokenizer.HasMoreTokens()) {
        const auto line = tokenizer.GetNextToken().Trim().Trim(false);
        if (line.empty())
            continue;
        auto root = NativePath(line).lexically_normal();
        if (std::find(roots.begin(), roots.end(), root) == roots.end())
            roots.push_back(std::move(root));
    }
    return roots;
}

char LowerAscii(char ch)
{
    return ch >= 'A' && ch <= 'Z' ? static_cast<char>(ch + ('a' - 'A')) : ch;
}

std::string Lowercase(std::string_view text)
{
    std::string lower(text);
    std::transform(lower.begin(), lower.end(), lower.begin(), LowerAscii);
    return lower;
}

std::string AsciiPathComponent(const fs::path& component)
{
    std::string result;
    for (const auto ch : component.native()) {
        if (ch == 0 || static_cast<unsigned long>(ch) > 127)
            return {};
        result.push_back(static_cast<char>(ch));
    }
    return result;
}

bool IsIdentifier(std::string_view name)
{
    return !name.empty() && name.size() <= MaxIdentifier &&
           IsIdentifierStart(name.front()) &&
           std::all_of(name.begin(), name.end(), IsAsciiIdentifier);
}

template <typename AddName>
void ReadIdentifiers(std::string_view source, const LocalSymbols& syntax, AddName addName)
{
    std::size_t position = 0;
    while (position < source.size()) {
        const char ch = source[position];
        if (!IsAsciiIdentifier(ch)) {
            position = std::max(position + 1, syntax.skipText(source, position));
            continue;
        }
        const auto start = position++;
        while (position < source.size() && IsAsciiIdentifier(source[position]))
            ++position;
        if (IsIdentifierStart(ch) && position - start <= MaxIdentifier)
            addName(source.substr(start, position - start));
    }
}

using WordSet = std::unordered_set<std::string>;
using WordList = std::vector<std::string>;
using WordSets = std::map<Language, WordSet>;
using WordLists = std::map<Language, WordList>;

WordList SortedWords(WordSet& words, std::size_t limit = MaxNames)
{
    WordList sorted;
    sorted.reserve(words.size());
    while (!words.empty())
        sorted.push_back(std::move(words.extract(words.begin()).value()));
    if (sorted.size() > limit) {
        std::partial_sort(sorted.begin(), sorted.begin() + limit, sorted.end());
        sorted.resize(limit);
    } else {
        std::sort(sorted.begin(), sorted.end());
    }
    return sorted;
}

WordLists Finish(WordSets& indexes)
{
    WordLists lists;
    for (auto& [language, words] : indexes)
        lists.emplace(language, SortedWords(words));
    return lists;
}

WordList Builtins(const char* names)
{
    std::istringstream stream(names);
    WordList words{std::istream_iterator<std::string>(stream), std::istream_iterator<std::string>()};
    std::sort(words.begin(), words.end());
    words.erase(std::unique(words.begin(), words.end()), words.end());
    return words;
}

const WordLists& BuiltinNames()
{
    static const auto names = [] {
        WordLists lists;
        for (const auto* module : IntelligenceModules()) {
            if (module->localSymbols)
                lists.emplace(module->language, Builtins(module->localSymbols->builtins));
        }
        return lists;
    }();
    return names;
}

const LanguageIntelligence* SourceModule(std::string_view extension)
{
    for (const auto* module : IntelligenceModules()) {
        if (module->localSymbols && module->localSymbols->acceptsExtension(extension))
            return module;
    }
    return nullptr;
}

template <typename AddName>
void AddNameList(std::string_view text, AddName addName)
{
    if (text.compare(0, 3, "\xef\xbb\xbf") == 0)
        text.remove_prefix(3);
    while (!text.empty()) {
        const auto length = EndOfLine(text, 0);
        auto name = text.substr(0, length);
        while (!name.empty() && IsHorizontalSpace(name.front()))
            name.remove_prefix(1);
        while (!name.empty() && IsHorizontalSpace(name.back()))
            name.remove_suffix(1);
        if (IsIdentifier(name))
            addName(name);
        text.remove_prefix(std::min(length + 1, text.size()));
    }
}

std::string ReadSource(const fs::path& path, std::size_t limit, bool followLink)
{
    // Inspect the same open file used for the bounded read.
#ifdef _WIN32
    const HANDLE handle = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        followLink ? FILE_ATTRIBUTE_NORMAL : FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    const std::unique_ptr<void, decltype(&CloseHandle)> file(handle, CloseHandle);
    BY_HANDLE_FILE_INFORMATION info{};
    if (GetFileType(file.get()) != FILE_TYPE_DISK || !GetFileInformationByHandle(file.get(), &info)
        || (info.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
        return {};
    const auto size = (static_cast<std::uint64_t>(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
#else
    // A file in the directory listing could have been replaced by a FIFO.
    const int flags = O_RDONLY | O_NONBLOCK | O_CLOEXEC | O_NOCTTY;
    const wxFile file(open(path.c_str(), flags | (followLink ? 0 : O_NOFOLLOW)));
    struct stat info{};
    if (!file.IsOpened() || fstat(file.fd(), &info) != 0 || !S_ISREG(info.st_mode) || info.st_size < 0)
        return {};
    const auto size = static_cast<std::uintmax_t>(info.st_size);
#endif
    if (size == 0 || size > limit)
        return {};
    std::string source(static_cast<std::size_t>(size), '\0');
#ifdef _WIN32
    DWORD count = 0;
    if (!ReadFile(file.get(), source.data(), static_cast<DWORD>(source.size()), &count, nullptr))
        return {};
#else
    const auto count = read(file.fd(), source.data(), source.size());
    if (count < 0)
        return {};
#endif
    source.resize(static_cast<std::size_t>(count));
    return source;
}

// Scan budgets keep huge trees and generated sources from consuming unbounded
// memory. Each project and its external libraries have independent budgets.
class Scanner {
public:
    Scanner(const std::atomic<std::size_t>& latest, std::size_t revision)
        : latest_(latest), revision_(revision)
    {
    }

    void AddFile(const fs::path& path, const LanguageIntelligence* library, WordSets& words,
                 bool followLink = false)
    {
        if (path.empty() || Stopped())
            return;
        const auto extension = Lowercase(AsciiPathComponent(path.extension()));
        const bool nameList = library && extension == ".txt";
        const auto* module = nameList ? library : SourceModule(extension);
        if (!module || (library && module != library))
            return;

        ++files_;
        const auto& syntax = *module->localSymbols;
        auto& names = words[module->language];
        const auto addName = [&](std::string_view name) {
            if (names.size() < MaxNames)
                names.insert(syntax.ignoreCase ? Lowercase(name) : std::string(name));
        };
        if (!nameList) {
            const auto name = AsciiPathComponent(path.stem());
            if (IsIdentifier(name))
                addName(name);
        }

        if (!nameList && syntax.readContents && !syntax.readContents(extension, library != nullptr))
            return;

        const auto source = ReadSource(path, std::min(MaxFileBytes, MaxScanBytes - bytes_), followLink);
        bytes_ += source.size();
        if (source.find('\0') != std::string::npos)
            return; // Skip binary, including unsupported encodings such as UTF-16.

        if (nameList)
            AddNameList(source, addName);
        else
            ReadIdentifiers(source, syntax, addName);
    }

    void AddRoot(const fs::path& root, const LanguageIntelligence* library, WordSets& words)
    {
        if (root.empty() || Stopped())
            return;
        std::error_code error;
        if (fs::is_regular_file(root, error)) {
            AddFile(root, library, words, true);
            return;
        }
        fs::recursive_directory_iterator entry(root, fs::directory_options::skip_permission_denied, error);
        const fs::recursive_directory_iterator end;
        while (!error && entry != end && !Stopped()) {
            ++entries_;
            std::error_code statusError;
            const auto status = entry->symlink_status(statusError);
            if (!statusError && fs::is_directory(status)) {
                const auto name = entry->path().filename();
                if (entry.depth() >= 64 || name == ".git" || name == ".hg" || name == ".svn" ||
                    name == ".venv" || name == "node_modules")
                    entry.disable_recursion_pending();
            } else if (!statusError && fs::is_regular_file(status)) {
                // Name-list files are only read when explicitly listed in settings.
                if (!library || Lowercase(AsciiPathComponent(entry->path().extension())) != ".txt")
                    AddFile(entry->path(), library, words);
            }
            entry.increment(error);
        }
    }

private:
    bool Stopped() const
    {
        return latest_.load() != revision_ || entries_ >= MaxEntries || files_ >= MaxFiles;
    }

    const std::atomic<std::size_t>& latest_;
    std::size_t revision_;
    std::size_t entries_ = 0;
    std::size_t files_ = 0;
    std::size_t bytes_ = 0;
};

struct Request {
    fs::path projectRoot;
    fs::path currentFile;
    std::map<Language, std::vector<fs::path>> libraries;

    bool SameProject(const Request& other) const
    {
        return projectRoot == other.projectRoot &&
               (!projectRoot.empty() || currentFile == other.currentFile);
    }
};

struct Snapshot {
    std::shared_ptr<const WordLists> project;
    std::shared_ptr<const WordLists> libraries;
};

} // namespace

class WorkspaceSymbols::Worker {
public:
    Worker() : thread_(&Worker::Run, this) {}

    ~Worker()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            ++latest_;
        }
        wake_.notify_one();
        thread_.join();
    }

    void Schedule(Request request)
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (!request.SameProject(request_))
                snapshot_.project.reset();
            if (request.libraries != request_.libraries)
                snapshot_.libraries.reset();
            request_ = std::move(request);
            ++latest_;
        }
        wake_.notify_one();
    }

    Snapshot GetSnapshot() const
    {
        std::lock_guard<std::mutex> lock(mutex_);
        return snapshot_;
    }

private:
    void Run()
    {
        std::size_t revision = 0;
        for (;;) {
            Request request;
            bool scanLibraries;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [&] { return stopping_ || latest_.load() != revision; });
                if (stopping_)
                    return;
                request = request_;
                revision = latest_.load();
                scanLibraries = !snapshot_.libraries;
            }

            WordSets project;
            Scanner projectScan(latest_, revision);
            if (request.projectRoot.empty())
                projectScan.AddFile(request.currentFile, nullptr, project, true);
            else
                projectScan.AddRoot(request.projectRoot, nullptr, project);
            if (latest_.load() != revision)
                continue;

            auto projectNames = std::make_shared<const WordLists>(Finish(project));
            {
                std::lock_guard<std::mutex> lock(mutex_);
                if (latest_.load() != revision)
                    continue;
                snapshot_.project = std::move(projectNames);
            }
            if (!scanLibraries)
                continue;

            // Toolbox and vendor indexes can be larger than a project. Reuse
            // them across project changes and saves with the same settings.
            WordSets libraries;
            for (const auto& [language, roots] : request.libraries) {
                Scanner scan(latest_, revision);
                for (const auto& path : roots)
                    scan.AddRoot(path, &IntelligenceFor(language), libraries);
            }
            if (latest_.load() != revision)
                continue;

            auto libraryNames = std::make_shared<const WordLists>(Finish(libraries));
            std::lock_guard<std::mutex> lock(mutex_);
            if (latest_.load() == revision)
                snapshot_.libraries = std::move(libraryNames);
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable wake_;
    bool stopping_ = false;
    std::atomic<std::size_t> latest_{0};
    Request request_;
    Snapshot snapshot_;
    std::thread thread_;
};

WorkspaceSymbols::WorkspaceSymbols() : worker_(std::make_unique<Worker>()) {}
WorkspaceSymbols::~WorkspaceSymbols() = default;

bool WorkspaceSymbols::Schedule(const wxString& projectRoot, const Settings* settings,
                                const wxString& currentFile)
{
    Request request{NativePath(projectRoot), NativePath(currentFile), {}};
    if (settings) {
        for (const auto* module : IntelligenceModules()) {
            if (!module->localSymbols)
                continue;
            auto roots = ReadRoots(settings->*(module->localSymbols->libraryRoots));
            if (!roots.empty())
                request.libraries.emplace(module->language, std::move(roots));
        }
        if (request.projectRoot.empty() && request.currentFile.empty() && request.libraries.empty())
            return false;
    }
    worker_->Schedule(std::move(request));
    return true;
}

std::vector<wxString> WorkspaceSymbols::Complete(Language language, const wxString& prefix,
                                                const wxString& currentFileText) const
{
    const auto* syntax = IntelligenceFor(language).localSymbols;
    if (!syntax)
        return {};
    const bool foldCase = syntax->ignoreCase;
    const auto needle = foldCase ? Lowercase(Utf8(prefix)) : Utf8(prefix);
    std::vector<wxString> results;
    results.reserve(MaxResults);
    WordSet seen;
    auto appendMatches = [&](const WordList& words) {
        auto match = std::lower_bound(words.begin(), words.end(), needle);
        while (results.size() < MaxResults && match != words.end() &&
               match->compare(0, needle.size(), needle) == 0) {
            if (*match != needle && seen.insert(*match).second)
                results.push_back(wxString::FromUTF8(match->data(), match->size()));
            ++match;
        }
    };

    if (!currentFileText.empty() && currentFileText.size() <= MaxLiveText) {
        WordSet current;
        ReadIdentifiers(Utf8(currentFileText), *syntax, [&](std::string_view name) {
            if (name.size() <= needle.size())
                return;
            // Avoid materializing names that cannot reach the popup.
            const bool matches = foldCase
                ? std::equal(needle.begin(), needle.end(), name.begin(),
                    [](char lower, char source) { return lower == LowerAscii(source); })
                : name.compare(0, needle.size(), needle) == 0;
            if (matches)
                current.insert(foldCase ? Lowercase(name) : std::string(name));
        });
        appendMatches(SortedWords(current, MaxResults));
    }
    const auto appendIndex = [&](const WordLists& index) {
        if (const auto match = index.find(language); match != index.end())
            appendMatches(match->second);
    };
    const auto snapshot = worker_->GetSnapshot();
    if (snapshot.project)
        appendIndex(*snapshot.project);
    appendIndex(BuiltinNames());
    if (snapshot.libraries)
        appendIndex(*snapshot.libraries);
    return results;
}

} // namespace edlite
