// SPDX-License-Identifier: GPL-3.0-only

#include "SessionStore.h"

#include <wx/filename.h>
#include <wx/filefn.h>
#include <wx/stdpaths.h>

#include <nlohmann/json.hpp>

#include <cerrno>
#include <exception>
#include <system_error>
#include <utility>
#ifdef _WIN32
#include <wx/msw/wrapwin.h>
#else
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace edlite {
namespace {

using Json = nlohmann::json;

constexpr std::size_t maxSessionBytes = 32 * 1024 * 1024;
constexpr std::size_t maxTabCount = 512;

std::string ToUtf8(const wxString& value)
{
    const auto utf8 = value.utf8_str();
    return utf8.data() ? std::string(utf8.data(), utf8.length()) : std::string();
}

wxString ReadString(const Json& object, const char* key)
{
    const auto value = object.value(key, std::string());
    return wxString::FromUTF8(value.data(), value.size());
}

Json SerializeRevision(const FileRevision& revision)
{
    return {{"target", ToUtf8(revision.targetPath)}, {"exists", revision.exists},
            {"volume", revision.volume}, {"identity", revision.identity}, {"size", revision.size},
            {"links", revision.links}, {"modified", revision.modified},
            {"modifiedFraction", revision.modifiedFraction}, {"changed", revision.changed},
            {"changedFraction", revision.changedFraction}};
}

FileRevision RestoreRevision(const Json& data)
{
    FileRevision revision;
    revision.targetPath = ReadString(data, "target");
    revision.exists = data.value("exists", false);
    revision.volume = data.value("volume", std::uint64_t{});
    revision.identity = data.value("identity", std::uint64_t{});
    revision.size = data.value("size", std::uint64_t{});
    revision.links = data.value("links", std::uint64_t{});
    revision.modified = data.value("modified", std::int64_t{});
    revision.modifiedFraction = data.value("modifiedFraction", std::int64_t{});
    revision.changed = data.value("changed", std::int64_t{});
    revision.changedFraction = data.value("changedFraction", std::int64_t{});
    return revision;
}

bool PrivateDirectory(const wxString& path)
{
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.wc_str());
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY)
        && !(attributes & FILE_ATTRIBUTE_REPARSE_POINT);
#else
    struct stat info{};
    return lstat(path.utf8_str().data(), &info) == 0 && S_ISDIR(info.st_mode)
        && info.st_uid == geteuid() && !(info.st_mode & 077);
#endif
}

bool PrivateSessionFile(const wxString& path)
{
#ifdef _WIN32
    const DWORD attributes = GetFileAttributesW(path.wc_str());
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return GetLastError() == ERROR_FILE_NOT_FOUND;
    return !(attributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT));
#else
    struct stat info{};
    if (lstat(path.utf8_str().data(), &info) != 0)
        return errno == ENOENT;
    return S_ISREG(info.st_mode) && info.st_uid == geteuid() && !(info.st_mode & 077);
#endif
}

wxString SessionDirectory()
{
    return wxStandardPaths::Get().GetUserLocalDataDir() + "-recovery";
}

}  // namespace

SessionStore::~SessionStore()
{
    {
        std::lock_guard<std::mutex> guard(queueMutex_);
        stopping_ = true;
    }
    wake_.notify_one();
    if (worker_.joinable())
        worker_.join();
}

void SessionStore::StartWorker()
{
    if (worker_.joinable())
        return;
    try {
        worker_ = std::thread(&SessionStore::Work, this);
    } catch (const std::system_error&) {
        pendingSave_.reset();
        pendingClear_ = false;
        asyncError_ = "Could not start session recovery.";
    }
}

void SessionStore::QueueSave(SessionState session) { Queue(std::move(session)); }

void SessionStore::QueueClear() { Queue(std::nullopt); }

void SessionStore::Queue(std::optional<SessionState> session)
{
    const auto directory = SessionDirectory();
    std::lock_guard<std::mutex> guard(queueMutex_);
    queuedDirectory_ = directory;
    if (!session)
        pendingClear_ = true;
    pendingSave_ = std::move(session);
    StartWorker();
    wake_.notify_one();
}

bool SessionStore::Busy() const
{
    std::lock_guard<std::mutex> guard(queueMutex_);
    return working_ || pendingClear_ || pendingSave_.has_value();
}

wxString SessionStore::TakeError()
{
    std::lock_guard<std::mutex> guard(queueMutex_);
    return std::exchange(asyncError_, wxString());
}

void SessionStore::Work()
{
    for (;;) {
        bool clear;
        wxString directory;
        std::optional<SessionState> session;
        {
            std::unique_lock<std::mutex> guard(queueMutex_);
            wake_.wait(guard, [this] { return stopping_ || pendingClear_ || pendingSave_; });
            if (!pendingClear_ && !pendingSave_)
                return;
            working_ = true;
            directory = queuedDirectory_;
            clear = std::exchange(pendingClear_, false);
            if (!clear)
                session = std::exchange(pendingSave_, std::nullopt);
        }
        wxString error;
        try {
            std::lock_guard<std::mutex> state(stateMutex_);
            if (clear)
                ClearAt(directory, error);
            else
                SaveAt(directory, *session, error);
        } catch (const std::exception&) {
            error = "Could not write session recovery state.";
        }
        std::lock_guard<std::mutex> guard(queueMutex_);
        if (!error.empty())
            asyncError_ = std::move(error);
        working_ = false;
    }
}

bool SessionStore::Open(const wxString& directory, wxString& error)
{
    if (ready_) {
        if (PrivateDirectory(directory) && PrivateSessionFile(path_))
            return true;
        error = "The session recovery location is no longer private.";
        return false;
    }
    if (!wxFileName::DirExists(directory) && !wxFileName::Mkdir(directory, 0700, wxPATH_MKDIR_FULL)) {
        error = "Could not create the session recovery directory.";
        return false;
    }
    if (!PrivateDirectory(directory)) {
        error = "The session recovery directory is not private.";
        return false;
    }
    path_ = wxFileName(directory, "session.json").GetFullPath();
    if (!PrivateSessionFile(path_)) {
        error = "The recovery file must be a private regular file.";
        return false;
    }
    if (!InspectFile(path_, revision_, error))
        return false;
    // A redirected recovery file could otherwise cause a snapshot to replace
    // an unrelated file. The private directory and filename are app-owned.
    wxFileName absolute(path_);
    absolute.Normalize(wxPATH_NORM_DOTS | wxPATH_NORM_ABSOLUTE);
    if (!wxFileName(revision_.targetPath).SameAs(absolute) || revision_.links > 1) {
        error = "The recovery file must be a private regular file.";
        return false;
    }
    ready_ = true;
    return true;
}

bool SessionStore::Load(SessionState& session, wxString& error)
{
    const wxString directory = SessionDirectory();
    std::lock_guard<std::mutex> guard(stateMutex_);
    if (!Open(directory, error))
        return false;
    if (!revision_.exists) {
        session = {};
        return true;
    }
    if (revision_.size > maxSessionBytes) {
        error = "The saved session is too large.";
        readFailed_ = true;
        return false;
    }
    TextFile file;
    if (!ReadTextFile(revision_.targetPath, file, error, {}, maxSessionBytes, false)
        || file.revision != revision_) {
        error = "The recovery file changed while reading it.";
        readFailed_ = true;
        return false;
    }

    try {
        const auto record = Json::parse(file.utf8);
        const auto& values = record.at("tabs");
        if (record.at("version") != 1 || !values.is_array() || values.size() > maxTabCount) {
            error = "The saved session format is not supported.";
            readFailed_ = true;
            return false;
        }
        SessionState result;
        result.folder = ReadString(record, "folder");
        if (result.folder.find('\0') != wxString::npos) {
            error = "The saved session contains an invalid folder path.";
            readFailed_ = true;
            return false;
        }
        result.activeTab = record.value("active", 0);
        result.cleanShutdown = record.value("clean", false);
        for (const auto& data : values) {
            SessionTab tab;
            tab.path = ReadString(data, "path");
            tab.caret = data.value("caret", 0);
            tab.anchor = data.value("anchor", tab.caret);
            tab.modified = data.value("modified", false);
            tab.utf8 = data.value("text", std::string());
            const int encoding = data.value("encoding", 0);
            tab.revision = RestoreRevision(data.value("revision", Json::object()));
            if (encoding < 0 || encoding > static_cast<int>(TextEncoding::Utf16BEBom)
                || tab.utf8.find('\0') != std::string::npos || tab.path.find('\0') != wxString::npos
                || tab.revision.targetPath.find('\0') != wxString::npos) {
                error = "The saved session contains invalid tab data.";
                readFailed_ = true;
                return false;
            }
            tab.encoding = static_cast<TextEncoding>(encoding);
            result.tabs.push_back(std::move(tab));
        }
        session = std::move(result);
        readFailed_ = false;
        return true;
    } catch (const Json::exception&) {
        error = "The session recovery file could not be decoded.";
        readFailed_ = true;
        return false;
    }
}

bool SessionStore::Save(const SessionState& session, wxString& error)
{
    const wxString directory = SessionDirectory();
    std::lock_guard<std::mutex> guard(stateMutex_);
    return SaveAt(directory, session, error);
}

bool SessionStore::SaveAt(const wxString& directory, const SessionState& session, wxString& error)
{
    if (readFailed_) {
        error = "The existing recovery file could not be read and was preserved.";
        return false;
    }
    if (!Open(directory, error))
        return false;
    if (session.tabs.size() > maxTabCount) {
        error = "Too many tabs for one recovery snapshot.";
        return false;
    }
    // Reject oversized sessions before duplicating their text in JSON.
    std::size_t total = 0;
    for (const auto& tab : session.tabs) {
        if (tab.modified) {
            const auto size = tab.sharedUtf8 ? tab.sharedUtf8->size() : tab.utf8.size();
            if (size > maxSessionBytes - total) {
                error = "The recovery snapshot exceeds 32 MiB.";
                return false;
            }
            total += size;
        }
    }
    try {
        Json tabs = Json::array();
        for (const auto& tab : session.tabs) {
            const auto& content = tab.sharedUtf8 ? *tab.sharedUtf8 : tab.utf8;
            tabs.push_back({{"path", ToUtf8(tab.path)}, {"encoding", static_cast<int>(tab.encoding)},
                            {"caret", tab.caret}, {"anchor", tab.anchor}, {"modified", tab.modified},
                            {"text", tab.modified ? content : std::string()},
                            {"revision", SerializeRevision(tab.revision)}});
        }
        const Json record = {{"version", 1}, {"folder", ToUtf8(session.folder)},
                             {"active", session.activeTab}, {"clean", session.cleanShutdown},
                             {"tabs", std::move(tabs)}};
        const std::string bytes = record.dump();
        if (bytes.size() > maxSessionBytes) {
            error = "The recovery snapshot exceeds 32 MiB.";
            return false;
        }
        return SaveTextFile(path_, bytes, TextEncoding::Utf8, revision_, revision_, error, SavePrivacy::Private);
    } catch (const Json::exception&) {
        error = "Could not encode the session recovery snapshot.";
        return false;
    }
}

bool SessionStore::Clear(wxString& error)
{
    const wxString directory = SessionDirectory();
    std::lock_guard<std::mutex> guard(stateMutex_);
    return ClearAt(directory, error);
}

bool SessionStore::ClearAt(const wxString& directory, wxString& error)
{
    if (!ready_ && !wxFileName::DirExists(directory))
        return true;
    if (!Open(directory, error))
        return false;
    FileRevision current;
    if (!InspectFile(path_, current, error))
        return false;
    if (current != revision_) {
        error = "The recovery file changed and was not removed.";
        return false;
    }
    if (current.exists && !wxRemoveFile(path_)) {
        error = "Could not remove the recovery file.";
        return false;
    }
    ready_ = false;
    readFailed_ = false;
    return true;
}

}  // namespace edlite
