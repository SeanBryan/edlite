// SPDX-License-Identifier: GPL-3.0-only

#include "LanguageServer.h"
#include "ProcessLaunch.h"

#include <wx/event.h>
#include <wx/filename.h>
#include <wx/filesys.h>
#include <wx/log.h>
#include <wx/process.h>
#include <wx/stream.h>
#include <wx/timer.h>
#include <wx/utils.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <thread>
#include <utility>

#ifdef __UNIX__
#include <pthread.h>
#include <signal.h>
#endif

namespace {
using Json = nlohmann::json;
using Clock = std::chrono::steady_clock;

constexpr auto InitializeTimeout = std::chrono::seconds(20);
constexpr auto CompletionTimeout = std::chrono::seconds(15);
constexpr auto HoverTimeout = std::chrono::seconds(12);
constexpr auto ShutdownTimeout = std::chrono::milliseconds(900);
constexpr int activePollMs = 20;
constexpr int idlePollMs = 225;
constexpr int shutdownId = 0;
int shuttingDownProcesses = 0; // Accessed only on the GUI thread.
constexpr std::size_t MaxMessage = 16 * 1024 * 1024;
constexpr std::size_t MaxQueuedBytes = 2 * MaxMessage;
constexpr std::size_t ReadBudget = 256 * 1024;
constexpr std::size_t ErrorReadBudget = 64 * 1024;
constexpr std::size_t MaxHeader = 4096;

std::string ToUtf8(const wxString& text)
{
    const auto bytes = text.utf8_str();
    return bytes ? std::string(bytes.data(), bytes.length()) : std::string();
}

const Json& Member(const Json& object, const char* key)
{
    static const Json missing;
    const auto member = object.find(key);
    return member == object.end() ? missing : *member;
}

wxString Text(const Json& value)
{
    if (!value.is_string())
        return {};
    const auto& bytes = value.get_ref<const std::string&>();
    return wxString::FromUTF8(bytes.data(), bytes.size());
}

int Number(const Json& value, int fallback = -1)
{
    if (!value.is_number_integer())
        return fallback;
    const auto number = value.get<long long>();
    return number >= 0 && number <= std::numeric_limits<int>::max()
        ? static_cast<int>(number) : fallback;
}

std::string FileUri(const wxString& path)
{
    wxFileName file(path);
    file.MakeAbsolute();
    return ToUtf8(wxFileSystem::FileNameToURL(file));
}

int Utf16Units(unsigned char byte)
{
    if ((byte & 0xc0) == 0x80)  // UTF-8 continuation bytes count with their lead byte.
        return 0;
    return byte >= 0xf0 ? 2 : 1;
}

CompletionPosition Advance(CompletionPosition position, std::string_view text)
{
    for (std::size_t offset = 0; offset < text.size(); ++offset) {
        const unsigned char byte = text[offset];
        if (byte == '\r' || byte == '\n') {
            if (byte == '\r' && offset + 1 < text.size() && text[offset + 1] == '\n')
                ++offset;
            ++position.line;
            position.column = 0;
        } else {
            position.column += Utf16Units(byte);
        }
    }
    return position;
}

bool PositionBoundary(std::string_view text, std::size_t offset)
{
    if (offset == 0 || offset == text.size())
        return true;
    // LSP positions cannot split a UTF-8 character or a CRLF pair.
    return Utf16Units(text[offset]) != 0 && !(text[offset - 1] == '\r' && text[offset] == '\n');
}

Json IncrementalChange(std::string_view before, std::string_view after)
{
    const auto matchingPrefix = std::mismatch(before.begin(), before.end(), after.begin(), after.end());
    std::size_t start = matchingPrefix.first - before.begin();
    while (!PositionBoundary(before, start) || !PositionBoundary(after, start))
        --start;

    const auto matchingSuffix = std::mismatch(before.rbegin(), before.rend() - start,
                                              after.rbegin(), after.rend() - start);
    std::size_t oldEnd = before.size() - (matchingSuffix.first - before.rbegin());
    std::size_t newEnd = after.size() - (matchingSuffix.second - after.rbegin());
    while (!PositionBoundary(before, oldEnd) || !PositionBoundary(after, newEnd)) {
        ++oldEnd;
        ++newEnd;
    }

    const auto first = Advance({0, 0}, before.substr(0, start));
    const auto last = Advance(first, before.substr(start, oldEnd - start));
    return {{"text", std::string(after.substr(start, newEnd - start))}, {"range", {
        {"start", {{"line", first.line}, {"character", first.column}}},
        {"end", {{"line", last.line}, {"character", last.column}}}
    }}};
}

std::optional<CompletionPosition> DecodePosition(const Json& value)
{
    const int line = Number(Member(value, "line"));
    const int column = Number(Member(value, "character"));
    if (line < 0 || column < 0)
        return std::nullopt;
    return CompletionPosition{line, column};
}

std::optional<CompletionRange> DecodeRange(const Json& value)
{
    const auto start = DecodePosition(Member(value, "start"));
    const auto end = DecodePosition(Member(value, "end"));
    if (!start || !end || start->line > end->line ||
        (start->line == end->line && start->column > end->column))
        return std::nullopt;
    return CompletionRange{*start, *end};
}

std::optional<CompletionRange> DecodeReplaceRange(const Json& value)
{
    const auto& replace = Member(value, "replace");
    return DecodeRange(replace.is_null() ? value : replace);
}

bool SnippetNameByte(char ch)
{
    return (ch >= '0' && ch <= '9') || (ch >= 'a' && ch <= 'z')
        || (ch >= 'A' && ch <= 'Z') || ch == '_';
}

std::optional<wxString> PlainSnippet(const wxString& text)
{
    const std::string source = ToUtf8(text);
    std::string plain;
    int defaults = 0;
    for (std::size_t i = 0; i < source.size();) {
        const char ch = source[i++];
        if (ch == '\\' && i < source.size() && std::string_view("\\$},|").find(source[i]) != std::string_view::npos) {
            plain += source[i++];
            continue;
        }
        if (ch == '}' && defaults) {
            --defaults;
            continue;
        }
        if (ch != '$' || i == source.size()) {
            plain += ch;
            continue;
        }
        const bool braces = source[i] == '{';
        const auto begin = i + (braces ? 1 : 0);
        auto end = begin;
        while (end < source.size() && SnippetNameByte(source[end]))
            ++end;
        if (end == begin) {
            plain += '$';
            continue;
        }
        if (!braces) {
            i = end;
            continue;
        }
        if (end == source.size())
            return std::nullopt;
        i = end + 1;
        if (source[end] == '}')
            continue;
        if (source[end] == ':') {
            ++defaults;
            continue;
        }
        if (source[end] == '|') {
            bool first = true;
            for (; i < source.size(); ++i) {
                if (source[i] == '\\' && i + 1 < source.size()) {
                    if (first)
                        plain += source[i + 1];
                    ++i;
                } else if (source[i] == '|') {
                    break;
                } else if (source[i] == ',') {
                    first = false;
                } else if (first) {
                    plain += source[i];
                }
            }
            if (i + 1 >= source.size() || source[i + 1] != '}')
                return std::nullopt;
            i += 2;
            continue;
        }
        if (source[end] != '/')
            return std::nullopt;
        // A transform depends on live snippet state. Skip it while respecting
        // nested formatting expressions and escaped delimiters.
        int nesting = 1;
        for (; i < source.size() && nesting; ++i) {
            if (source[i] == '\\' && i + 1 < source.size())
                ++i;
            else if (source[i] == '{')
                ++nesting;
            else if (source[i] == '}')
                --nesting;
        }
        if (nesting)
            return std::nullopt;
    }
    if (defaults)
        return std::nullopt;
    return wxString::FromUTF8(plain.data(), plain.size());
}

CompletionBatch DecodeCompletions(const Json& result)
{
    const auto& entries = result.is_array() ? result : Member(result, "items");
    const auto& defaults = Member(result, "itemDefaults");
    CompletionBatch batch;
    batch.incomplete = Member(result, "isIncomplete") == true;
    if (!entries.is_array())
        return batch;

    batch.items.reserve(entries.size());
    for (const auto& entry : entries) {
        CompletionItem item;
        const int format = Number(Member(entry, "insertTextFormat"),
                                  Number(Member(defaults, "insertTextFormat"), 1));
        item.label = Text(Member(entry, "label"));
        if ((format != 1 && format != 2) || item.label.empty())
            continue;

        item.detail = Text(Member(entry, "detail"));
        item.filterText = Text(Member(entry, "filterText"));
        item.sortText = Text(Member(entry, "sortText"));
        const auto& edit = Member(entry, "textEdit");
        if (edit.is_object()) {
            const auto& range = Member(edit, "range");
            item.range = DecodeReplaceRange(range.is_null() ? edit : range);
            const auto& text = Member(edit, "newText");
            if (!item.range || !text.is_string())
                continue;
            item.insertText = Text(text);
        } else {
            item.range = DecodeReplaceRange(Member(defaults, "editRange"));
            const auto& editText = Member(entry, "textEditText");
            const auto& insertText = Member(entry, "insertText");
            if (item.range && editText.is_string())
                item.insertText = Text(editText);
            else if (insertText.is_string())
                item.insertText = Text(insertText);
            else
                item.insertText = item.label;
        }

        if (format == 2) {
            const auto plain = PlainSnippet(item.insertText);
            if (!plain || plain->empty())
                continue;
            item.insertText = *plain;
        }
        if (item.insertText.find(wxUniChar(0)) != wxString::npos)
            continue;

        const auto& extraEdits = Member(entry, "additionalTextEdits");
        if (extraEdits.is_array()) {
            for (const auto& extraEdit : extraEdits) {
                const auto range = DecodeRange(Member(extraEdit, "range"));
                const auto& text = Member(extraEdit, "newText");
                if (range && text.is_string()) {
                    auto insertion = Text(text);
                    if (insertion.find(wxUniChar(0)) == wxString::npos)
                        item.additionalEdits.push_back({*range, std::move(insertion)});
                }
            }
        }
        batch.items.push_back(std::move(item));
    }
    return batch;
}

wxString LocalPath(const Json& uri)
{
    wxString url = Text(uri);
    if (!url.StartsWith("file:///") || url.find(wxUniChar(0)) != wxString::npos)
        return {};
#ifdef __WXMSW__
    // Some servers escape the drive colon, but wxFileSystem recognizes the
    // Windows drive while examining the URI prefix, before unescaping it.
    if (url.length() > 12 && url[12] == '/' && url.Mid(9, 3).CmpNoCase("%3A") == 0)
        url = url.Left(9) + ":" + url.Mid(12);
#endif
    auto name = wxFileSystem::URLToFileName(url);
    if (!name.IsAbsolute() || !name.Normalize(wxPATH_NORM_DOTS))
        return {};
    const wxString path = name.GetFullPath();
    return path.StartsWith("//") || path.StartsWith("\\\\")
        || path.find(wxUniChar(0)) != wxString::npos ? wxString() : path;
}

DefinitionReply DecodeDefinition(const Json& message)
{
    DefinitionReply reply;
    reply.error = Text(Member(Member(message, "error"), "message"));
    if (!reply.error.empty())
        return reply;

    const auto& result = Member(message, "result");
    const auto append = [&reply](const Json& location) {
        const auto& target = Member(location, "targetUri");
        const auto file = LocalPath(target.is_null() ? Member(location, "uri") : target);
        const auto range = DecodeRange(Member(location, target.is_null() ? "range" : "targetSelectionRange"));
        if (range && !file.empty())
            reply.locations.push_back({file, *range});
    };
    if (result.is_array()) {
        for (const auto& location : result)
            append(location);
    } else {
        append(result);
    }
    return reply;
}

wxString MessageText(const Json& value)
{
    return value.is_string() ? Text(value) : Text(Member(value, "value"));
}

wxString DecodeHover(const Json& result)
{
    const auto& contents = Member(result, "contents");
    if (!contents.is_array())
        return MessageText(contents);

    wxString text;
    for (const auto& part : contents) {
        const auto section = MessageText(part);
        if (section.empty())
            continue;
        if (!text.empty())
            text += "\n\n";
        text += section;
    }
    return text;
}

HoverReply DecodeHoverReply(const Json& message)
{
    const auto& error = Member(message, "error");
    if (!error.is_object())
        return {DecodeHover(Member(message, "result"))};
    const auto& code = Member(error, "code");
    if (!code.is_number_integer())
        return {};
    const auto errorCode = code.get<long long>();
    // LSP ContentModified and ServerCancelled can occur while a document or
    // its imports are being analyzed, even when the client kept the pointer still.
    return {{}, errorCode == -32801 || errorCode == -32802};
}

bool ReadAvailable(wxInputStream& stream, std::string& destination, std::size_t budget)
{
    char chunk[4096];
    while (budget && stream.CanRead()) {
        // wxInputStream::Read also checks CanRead after each partial read.
        stream.Read(chunk, std::min(budget, sizeof(chunk)));
        const std::size_t read = stream.LastRead();
        if (!read)
            break;
        destination.append(chunk, read);
        budget -= read;
    }
    return stream.GetLastError() == wxSTREAM_NO_ERROR || stream.Eof();
}

std::optional<std::size_t> ContentLength(std::string_view header)
{
    constexpr std::string_view key = "Content-Length:";
    while (!header.empty()) {
        const auto newline = header.find("\r\n");
        auto field = header.substr(0, newline);
        if (field.size() >= key.size() &&
            std::equal(key.begin(), key.end(), field.begin(), [](char a, char b) {
                if (a >= 'A' && a <= 'Z') a += 'a' - 'A';
                if (b >= 'A' && b <= 'Z') b += 'a' - 'A';
                return a == b;
            })) {
            field.remove_prefix(key.size());
            while (!field.empty() && (field.front() == ' ' || field.front() == '\t'))
                field.remove_prefix(1);
            while (!field.empty() && (field.back() == ' ' || field.back() == '\t'))
                field.remove_suffix(1);
            std::size_t bytes = 0;
            const auto parsed = std::from_chars(field.data(), field.data() + field.size(), bytes);
            if (parsed.ec == std::errc() && parsed.ptr == field.data() + field.size() &&
                bytes > 0 && bytes <= MaxMessage)
                return bytes;
            return std::nullopt;
        }
        if (newline == std::string_view::npos)
            break;
        header.remove_prefix(newline + 2);
    }
    return std::nullopt;
}

// wxProcess owns each pipe. Only this worker touches stdin, since a full pipe
// can block a write. stdout and stderr are polled separately on the GUI thread.
class PipeWriter {
public:
    void Start(wxOutputStream* stream)
    {
        stopping_ = false;
        failed_ = false;
        thread_ = std::thread([this, stream] { Run(*stream); });
    }

    bool Queue(std::string frame)
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (failed_ || pendingBytes_ + frame.size() > MaxQueuedBytes)
            return false;
        pendingBytes_ += frame.size();
        queue_.push_back(std::move(frame));
        wake_.notify_one();
        return true;
    }

    bool Failed() const { return failed_; }

    // Stop or kill the child before joining so a blocked pipe write can return.
    void Join()
    {
        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopping_ = true;
            queue_.clear();
            pendingBytes_ = 0;
        }
        wake_.notify_one();
        if (thread_.joinable())
            thread_.join();
    }

private:
    void Run(wxOutputStream& stream)
    {
#ifdef __UNIX__
        // A child can exit between two writes. Let write() return EPIPE instead
        // of delivering SIGPIPE to the editor. The mask is local to this thread.
        sigset_t signals;
        sigemptyset(&signals);
        sigaddset(&signals, SIGPIPE);
        sigaddset(&signals, SIGCHLD);  // Let wx's main event loop handle child exits.
        pthread_sigmask(SIG_BLOCK, &signals, nullptr);
#endif
        for (;;) {
            std::string frame;
            {
                std::unique_lock<std::mutex> lock(mutex_);
                wake_.wait(lock, [this] { return stopping_ || !queue_.empty(); });
                if (stopping_)
                    return;
                frame = std::move(queue_.front());
                queue_.pop_front();
                pendingBytes_ -= frame.size();
            }

            std::size_t offset = 0;
            while (offset < frame.size()) {
                stream.Write(frame.data() + offset, frame.size() - offset);
                if (!stream.IsOk()) {
                    failed_ = true;
                    return;
                }
                const std::size_t written = stream.LastWrite();
                offset += written;
                if (!written) {
                    // wxMSW uses a nonblocking write pipe. A full pipe can
                    // temporarily accept zero bytes without setting an error.
                    std::unique_lock<std::mutex> lock(mutex_);
                    if (wake_.wait_for(lock, std::chrono::milliseconds(5), [this] { return stopping_; }))
                        return;
                }
            }
        }
    }

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<std::string> queue_;
    std::size_t pendingBytes_ = 0;
    std::thread thread_;
    bool stopping_ = false;
    std::atomic<bool> failed_{false};
};
}  // namespace

int Utf16Length(const wxString& text)
{
    int length = 0;
    for (unsigned char byte : ToUtf8(text))
        length += Utf16Units(byte);
    return length;
}

class LanguageServer::Impl : public wxEvtHandler {
public:
    Impl() : timer_(this)
    {
        Bind(wxEVT_TIMER, &Impl::Poll, this);
    }

    ~Impl() override { Stop(); }

    bool Start(const wxString& command, const wxArrayString& arguments,
               const wxString& rootDirectory, StatusCallback status,
               const wxString& pythonInterpreter, DiagnosticsCallback diagnostics);
    void Stop();
    void Retire(std::unique_ptr<Impl> owner);
    bool IsRunning() const { return process_ != nullptr; }
    bool IsReady() const { return ready_; }
    void SetDocument(const wxString& path, const wxString& languageId, const wxString& text);
    void SaveDocument(const wxString& path);
    void CloseDocument(const wxString& path);
    void Complete(const wxString& path, int line, int column, CompletionCallback callback,
                  const wxString& triggerCharacter, bool retriggerIncomplete);
    void CancelCompletion();
    void Hover(const wxString& path, int line, int column, HoverCallback callback);
    void CancelHover();
    void Definition(const wxString& path, int line, int column, DefinitionCallback callback);
    void CancelDefinition();

private:
    class Child : public wxProcess {
    public:
        explicit Child(Impl& owner) : owner_(&owner) { Redirect(); }
        void ForgetOwner() { owner_ = nullptr; }
        void Adopt(std::unique_ptr<Impl> owner) { formerServer_ = std::move(owner); }
        void OnTerminate(int, int status) override
        {
            if (owner_)
                owner_->OnExit(status);
            delete this;
        }
    private:
        Impl* owner_;
        // App or folder close can release the client before the server exits.
        // wxProcess keeps ownership until wx delivers the exit notification.
        std::unique_ptr<Impl> formerServer_;
    };

    struct Document {
        wxString path;
        std::string languageId;
        std::string text;
        int version = 0;
        std::optional<std::string> pendingSavedText = {};
    };

    struct CompletionRequest {
        int id = 0;
        std::string uri;
        int line;
        int column;
        std::string trigger;
        bool retrigger;
        CompletionCallback callback;
        Clock::time_point sentAt;
    };

    template <typename Callback>
    struct PositionRequest {
        int id = 0;
        std::string uri;
        int line;
        int column;
        Callback callback;
        Clock::time_point sentAt;
    };

    bool Send(Json message);
    bool Notify(const char* method, Json parameters);
    template <typename RequestType>
    void SendPositionRequest(RequestType& request, const char* method, Json context = {});
    template <typename RequestType>
    void CancelRequest(std::optional<RequestType>& request);
    template <typename RequestType, typename MakeReply>
    void ExpireRequest(std::optional<RequestType>& request, Clock::duration timeout, MakeReply makeReply);
    void CancelDocumentRequests(const std::string& uri);
    using Documents = std::map<std::string, Document>;
    Documents::iterator FindDocument(const wxString& path);
    void SendOpen(const std::string& uri, Document& document);
    void SendSave(const std::string& uri, const std::string& text);
    void RequestCompletion();
    void RequestHover();
    void RequestDefinition();
    void SendShutdown();
    void KillChild();
    void UpdatePollInterval();
    void Poll(wxTimerEvent&);
    void Dispatch(const Json& message);
    void PublishDiagnostics(const Json& parameters);
    void Answer(const Json& id, const wxString& method, const Json& params);
    void Initialize(const Json& message);
    void OnExit(int status);
    void Fail(const wxString& reason);
    void Reset();

    Child* process_ = nullptr;  // OnTerminate deletes the child, including after Stop.
    long pid_ = 0;
    PipeWriter writer_;
    wxTimer timer_;
    StatusCallback status_;
    DiagnosticsCallback diagnostics_;
    wxString command_;
    Json folders_ = Json::array();
    Documents documents_;
    std::optional<CompletionRequest> completion_;
    std::optional<PositionRequest<HoverCallback>> hover_;
    std::optional<PositionRequest<DefinitionCallback>> definition_;
    std::string input_;
    std::string errors_;
    Json triggers_;
    Clock::time_point startedAt_;
    Clock::time_point shutdownDeadline_;
    int nextId_ = 2;  // The initialize request uses identifier 1.
    int syncKind_ = 1;
    bool openClose_ = true;
    bool saveSupported_ = false;
    bool saveIncludesText_ = false;
    bool ready_ = false;
    bool hoverSupported_ = false;
    bool definitionSupported_ = false;
    bool retiring_ = false;
    bool shutdownSent_ = false;
    bool exitSent_ = false;
    bool killSent_ = false;
};

bool LanguageServer::Impl::Start(const wxString& command, const wxArrayString& arguments,
                                 const wxString& rootDirectory, StatusCallback status,
                                 const wxString& pythonInterpreter, DiagnosticsCallback diagnostics)
{
    Stop();
    status_ = std::move(status);
    diagnostics_ = std::move(diagnostics);
    command_ = command;
    wxString launchError;
    const auto launch = edlite::PrepareProcessLaunch(command, arguments, rootDirectory, launchError);
    if (!launch) {
        Fail(command + ": " + launchError);
        return false;
    }

    wxExecuteEnv environment;
    environment.cwd = rootDirectory;
    auto child = std::make_unique<Child>(*this);
    {
        wxLogNull suppressLaunchDialog;
        pid_ = launch->Start(wxEXEC_ASYNC | wxEXEC_MAKE_GROUP_LEADER, child.get(), environment);
    }
    if (pid_ <= 0) {
        Fail("Unable to start " + command + ".");
        return false;
    }
    process_ = child.release();
    writer_.Start(process_->GetOutputStream());
    startedAt_ = Clock::now();
    timer_.Start(activePollMs);

    const Json rootUri = rootDirectory.empty() ? Json(nullptr) : Json(FileUri(rootDirectory));
    if (!rootDirectory.empty()) {
        const auto directory = wxFileName::DirName(rootDirectory);
        const auto parts = directory.GetDirs();
        const auto name = parts.empty() ? rootDirectory : parts.Last();
        folders_.push_back({{"uri", rootUri}, {"name", ToUtf8(name)}});
    }

    const Json capabilities = {
        {"general", {{"positionEncodings", {"utf-16"}}}},
        {"offsetEncoding", {"utf-16"}},  // Also support the older clangd extension.
        {"workspace", {{"workspaceFolders", true}}},
        {"textDocument", {
            {"synchronization", {{"didSave", true}}},
            {"completion", {
                {"contextSupport", true},
                {"completionItem", {{"snippetSupport", false}, {"insertReplaceSupport", true}}},
                {"completionList", {{"itemDefaults", {"editRange", "insertTextFormat"}}}}
            }},
            {"publishDiagnostics", {{"versionSupport", true}}},
            {"hover", {{"contentFormat", {"plaintext", "markdown"}}}},
            {"definition", {{"linkSupport", true}}}
        }}
    };
    Json parameters = {
        {"processId", wxGetProcessId()}, {"clientInfo", {{"name", "edlite"}}},
        {"rootUri", rootUri}, {"workspaceFolders", folders_}, {"capabilities", capabilities}
    };
    if (!pythonInterpreter.empty())
        parameters["initializationOptions"] = {{"pythonPath", ToUtf8(pythonInterpreter)}};
    if (!Send({{"id", 1}, {"method", "initialize"}, {"params", std::move(parameters)}}))
        return false;
    if (status_)
        status_("Starting " + command + "...");
    return true;
}

void LanguageServer::Impl::Stop()
{
    if (process_) {
        process_->ForgetOwner();
        KillChild();
        process_ = nullptr;
    }
    Reset();
}

void LanguageServer::Impl::Retire(std::unique_ptr<Impl> owner)
{
    if (!process_)
        return;
    process_->Adopt(std::move(owner));
    retiring_ = true;
    ++shuttingDownProcesses;
    shutdownDeadline_ = Clock::now() + ShutdownTimeout;
    status_ = {};
    diagnostics_ = {};
    completion_.reset();
    hover_.reset();
    definition_.reset();
    UpdatePollInterval();
    if (ready_)
        SendShutdown();
}

void LanguageServer::Impl::KillChild()
{
    if (!process_ || killSent_)
        return;
    killSent_ = true;
    const auto pid = static_cast<int>(pid_);
    if (wxProcess::Kill(pid, wxSIGKILL, wxKILL_CHILDREN) != wxKILL_OK)
        wxProcess::Kill(pid, wxSIGKILL);
}

void LanguageServer::Impl::SendShutdown()
{
    if (!shutdownSent_) {
        shutdownSent_ = true;
        Send({{"id", shutdownId}, {"method", "shutdown"}});
    }
}

void LanguageServer::Impl::UpdatePollInterval()
{
    if (!process_)
        return;
    const int interval = !ready_ || retiring_ || completion_ || hover_ || definition_
        || !input_.empty() ? activePollMs : idlePollMs;
    if (!timer_.IsRunning() || timer_.GetInterval() != interval)
        timer_.Start(interval);
}

void LanguageServer::Impl::Reset()
{
    writer_.Join();
    timer_.Stop();
    ready_ = false;
    pid_ = 0;
    nextId_ = 2;
    syncKind_ = 1;
    openClose_ = true;
    saveSupported_ = false;
    saveIncludesText_ = false;
    status_ = {};
    if (diagnostics_) {
        for (const auto& entry : documents_)
            diagnostics_(entry.second.path, {});
    }
    diagnostics_ = {};
    documents_.clear();
    completion_.reset();
    hover_.reset();
    definition_.reset();
    hoverSupported_ = definitionSupported_ = false;
    folders_ = Json::array();
    triggers_ = nullptr;
    shutdownSent_ = exitSent_ = killSent_ = false;
    input_.clear();
    errors_.clear();
}

void LanguageServer::Impl::Fail(const wxString& reason)
{
    if (retiring_) {
        KillChild();
        return;
    }
    const auto status = status_;
    auto hover = hover_ ? std::move(hover_->callback) : HoverCallback();
    auto definition = definition_ ? std::move(definition_->callback) : DefinitionCallback();
    Stop();
    if (status)
        status(reason);
    if (hover)
        hover({});
    if (definition)
        definition({{}, reason});
}

void LanguageServer::Impl::OnExit(int status)
{
    if (retiring_) {
        process_ = nullptr;
        --shuttingDownProcesses;
        retiring_ = false;
        Reset();
        return;
    }
    if (auto* stream = process_->GetErrorStream())
        ReadAvailable(*stream, errors_, ErrorReadBudget);
    auto message = wxString::Format("%s exited with status %d.", command_, status);
    const auto lastLine = wxString::FromUTF8(errors_.c_str()).Trim().AfterLast('\n').Trim(false);
    if (!lastLine.empty())
        message += " " + lastLine.Left(160);
    process_ = nullptr;
    Fail(message);
}

bool LanguageServer::Impl::Send(Json message)
{
    if (!process_)
        return false;
    message["jsonrpc"] = "2.0";
    const auto body = message.dump(-1, ' ', false, Json::error_handler_t::replace);
    if (body.size() > MaxMessage ||
        !writer_.Queue("Content-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body)) {
        Fail(command_ + " could not keep up with editor messages.");
        return false;
    }
    UpdatePollInterval();
    return true;
}

bool LanguageServer::Impl::Notify(const char* method, Json parameters)
{
    return Send({{"method", method}, {"params", std::move(parameters)}});
}

template <typename RequestType>
void LanguageServer::Impl::SendPositionRequest(RequestType& request, const char* method, Json context)
{
    Json params = {{"textDocument", {{"uri", request.uri}}},
                   {"position", {{"line", request.line}, {"character", request.column}}}};
    if (!context.is_null())
        params["context"] = std::move(context);

    request.id = nextId_++;
    request.sentAt = Clock::now();
    Send({{"id", request.id}, {"method", method}, {"params", std::move(params)}});
}

template <typename RequestType>
void LanguageServer::Impl::CancelRequest(std::optional<RequestType>& request)
{
    if (!request)
        return;
    const int id = request->id;
    request.reset();
    if (id)
        Notify("$/cancelRequest", {{"id", id}});
}

template <typename RequestType, typename MakeReply>
void LanguageServer::Impl::ExpireRequest(std::optional<RequestType>& request,
                                         Clock::duration timeout, MakeReply makeReply)
{
    if (!request || !request->id || Clock::now() - request->sentAt <= timeout)
        return;
    auto callback = std::move(request->callback);
    CancelRequest(request);
    if (callback)
        callback(makeReply());
}

void LanguageServer::Impl::CancelDocumentRequests(const std::string& uri)
{
    if (completion_ && completion_->uri == uri)
        CancelCompletion();
    if (hover_ && hover_->uri == uri)
        CancelHover();
    if (definition_ && definition_->uri == uri)
        CancelDefinition();
}

LanguageServer::Impl::Documents::iterator LanguageServer::Impl::FindDocument(const wxString& path)
{
    if (path.empty())
        return documents_.end();
    const auto document = documents_.find(FileUri(path));
#ifdef __WXMSW__
    if (document == documents_.end()) {
        return std::find_if(documents_.begin(), documents_.end(), [&path](const auto& entry) {
            return entry.second.path.CmpNoCase(path) == 0;
        });
    }
#endif
    return document;
}

void LanguageServer::Impl::SendOpen(const std::string& uri, Document& document)
{
    document.version = 1;
    if (openClose_) {
        Notify("textDocument/didOpen", {{"textDocument", {
            {"uri", uri}, {"languageId", document.languageId},
            {"version", document.version}, {"text", document.text}
        }}});
    }
}

void LanguageServer::Impl::SendSave(const std::string& uri, const std::string& text)
{
    if (!saveSupported_)
        return;
    Json params = {{"textDocument", {{"uri", uri}}}};
    if (saveIncludesText_)
        params["text"] = text;
    Notify("textDocument/didSave", std::move(params));
}

void LanguageServer::Impl::SaveDocument(const wxString& path)
{
    if (!process_)
        return;
    const auto document = FindDocument(path);
    if (document == documents_.end())
        return;
    if (ready_)
        SendSave(document->first, document->second.text);
    else
        document->second.pendingSavedText = document->second.text;
}

void LanguageServer::Impl::SetDocument(const wxString& path, const wxString& languageId,
                                       const wxString& text)
{
    if (!process_ || path.empty())
        return;
    const auto language = ToUtf8(languageId);
    auto bytes = ToUtf8(text);
    const auto document = FindDocument(path);
    const auto uri = document == documents_.end() ? FileUri(path) : document->first;
    if (document != documents_.end() && document->second.languageId == language &&
        document->second.text == bytes)
        return;
    CancelDocumentRequests(uri);
    if (!process_)
        return;

    if (document == documents_.end() || document->second.languageId != language) {
        CloseDocument(path);
        if (!process_)
            return;
        auto& opened = documents_.emplace(uri, Document{path, language, std::move(bytes)}).first->second;
        if (ready_)
            SendOpen(uri, opened);
        return;
    }

    auto& changed = document->second;
    if (ready_ && syncKind_ != 0) {
        // Send just the differing range when the server supports incremental sync.
        Json change = syncKind_ == 2 ? IncrementalChange(changed.text, bytes) : Json{{"text", bytes}};
        const int version = ++changed.version;
        changed.text = std::move(bytes);
        Notify("textDocument/didChange", {{"textDocument", {{"uri", uri}, {"version", version}}},
                                           {"contentChanges", Json::array({std::move(change)})}});
    } else {
        changed.text = std::move(bytes);
    }
}

void LanguageServer::Impl::CloseDocument(const wxString& path)
{
    if (!process_ || path.empty())
        return;
    const auto document = FindDocument(path);
    if (document == documents_.end())
        return;
    const auto uri = document->first;
    CancelDocumentRequests(uri);
    if (documents_.erase(uri) && ready_ && openClose_)
        Notify("textDocument/didClose", {{"textDocument", {{"uri", uri}}}});
}

void LanguageServer::Impl::Complete(const wxString& path, int line, int column,
                                    CompletionCallback callback, const wxString& triggerCharacter,
                                    bool retriggerIncomplete)
{
    CancelCompletion();
    const auto document = FindDocument(path);
    if (!process_ || document == documents_.end() || line < 0 || column < 0)
        return;
    completion_ = CompletionRequest{
        0, document->first, line, column, ToUtf8(triggerCharacter), retriggerIncomplete, std::move(callback), {}};
    if (ready_)
        RequestCompletion();
}

void LanguageServer::Impl::RequestCompletion()
{
    if (!completion_)
        return;
    auto& request = *completion_;
    // LSP trigger kind 3 means continuing a response marked isIncomplete.
    Json context = {{"triggerKind", request.retrigger ? 3 : 1}};
    for (const auto& trigger : triggers_) {
        if (trigger == request.trigger) {
            context = {{"triggerKind", 2}, {"triggerCharacter", request.trigger}};
            break;
        }
    }
    SendPositionRequest(request, "textDocument/completion", std::move(context));
}

void LanguageServer::Impl::CancelCompletion() { CancelRequest(completion_); }

void LanguageServer::Impl::Hover(const wxString& path, int line, int column,
                                 HoverCallback callback)
{
    CancelHover();
    const auto document = FindDocument(path);
    if (!process_ || document == documents_.end() || line < 0 || column < 0) {
        if (callback)
            callback({});
        return;
    }
    hover_ = PositionRequest<HoverCallback>{0, document->first, line, column, std::move(callback), {}};
    if (ready_)
        RequestHover();
}

void LanguageServer::Impl::RequestHover()
{
    if (!hover_)
        return;
    if (!hoverSupported_) {
        auto callback = std::move(hover_->callback);
        hover_.reset();
        if (callback)
            callback({});
        return;
    }
    SendPositionRequest(*hover_, "textDocument/hover");
}

void LanguageServer::Impl::CancelHover() { CancelRequest(hover_); }

void LanguageServer::Impl::Definition(const wxString& path, int line, int column,
                                     DefinitionCallback callback)
{
    CancelDefinition();
    const auto document = FindDocument(path);
    if (!process_ || document == documents_.end() || line < 0 || column < 0) {
        if (callback)
            callback({{}, "The language server has no active document."});
        return;
    }
    definition_ = PositionRequest<DefinitionCallback>{
        0, document->first, line, column, std::move(callback), {}};
    if (ready_)
        RequestDefinition();
}

void LanguageServer::Impl::RequestDefinition()
{
    if (!definition_)
        return;
    if (!definitionSupported_) {
        auto callback = std::move(definition_->callback);
        definition_.reset();
        if (callback)
            callback({{}, "This language server does not provide definitions."});
        return;
    }
    SendPositionRequest(*definition_, "textDocument/definition");
}

void LanguageServer::Impl::CancelDefinition() { CancelRequest(definition_); }

void LanguageServer::Impl::Poll(wxTimerEvent&)
{
    if (!process_)
        return;
    UpdatePollInterval();
    if (retiring_ && Clock::now() >= shutdownDeadline_) {
        KillChild();
        return;
    }
    if (auto* stream = process_->GetErrorStream()) {
        ReadAvailable(*stream, errors_, ErrorReadBudget);
        if (errors_.size() > MaxHeader)
            errors_.erase(0, errors_.size() - MaxHeader);
    }
    if (writer_.Failed()) {
        Fail("Lost the connection to " + command_ + ".");
        return;
    }
    if (!retiring_ && !ready_ && Clock::now() - startedAt_ > InitializeTimeout) {
        Fail(command_ + " did not finish starting.");
        return;
    }
    ExpireRequest(completion_, CompletionTimeout, [] {
        return CompletionBatch{{}, false, "Completion request timed out"};
    });
    ExpireRequest(hover_, HoverTimeout, [] { return HoverReply{{}, true}; });
    ExpireRequest(definition_, CompletionTimeout, [] {
        return DefinitionReply{{}, "The definition request timed out."};
    });
    if (!process_)
        return;
    if (!ReadAvailable(*process_->GetInputStream(), input_, ReadBudget)) {
        Fail("Unable to read messages from " + command_ + ".");
        return;
    }

    // Limit each timer tick to keep redraws and typing responsive during indexing.
    for (int messages = 0; messages < 16 && process_; ++messages) {
        const auto delimiter = input_.find("\r\n\r\n");
        if (delimiter == std::string::npos && input_.size() <= MaxHeader)
            return;
        const auto header = std::string_view(input_).substr(0, delimiter);
        const auto bytes = header.size() <= MaxHeader ? ContentLength(header) : std::nullopt;
        if (!bytes) {
            Fail("Invalid message header from " + command_ + ".");
            return;
        }
        const auto bodyAt = delimiter + 4;
        const auto end = bodyAt + *bytes;
        if (input_.size() < end)
            return;
        const auto message = Json::parse(input_.data() + bodyAt, input_.data() + end, nullptr, false);
        input_.erase(0, end);
        if (message.is_discarded()) {
            Fail("Invalid JSON message from " + command_ + ".");
            return;
        }
        Dispatch(message);
    }
}

void LanguageServer::Impl::Dispatch(const Json& message)
{
    const auto& id = Member(message, "id");
    const auto method = Text(Member(message, "method"));
    const int number = Number(id);
    if (retiring_) {
        if (method.empty() && number == 1 && !ready_) {
            ready_ = true;
            Notify("initialized", Json::object());
            SendShutdown();
        } else if (method.empty() && number == shutdownId && shutdownSent_ && !exitSent_) {
            exitSent_ = true;
            Send({{"method", "exit"}});
        } else if (!method.empty() && !id.is_null()) {
            Send({{"id", id}, {"error", {{"code", -32600}, {"message", "Client is shutting down"}}}});
        }
        return;
    }
    if (!method.empty()) {
        if (!id.is_null())
            Answer(id, method, Member(message, "params"));
        else if (method == "textDocument/publishDiagnostics")
            PublishDiagnostics(Member(message, "params"));
        return;
    }
    if (number == 1 && !ready_) {
        Initialize(message);
    } else if (completion_ && number > 0 && completion_->id == number) {
        auto callback = std::move(completion_->callback);
        completion_.reset();
        if (callback) {
            auto batch = DecodeCompletions(Member(message, "result"));
            batch.error = Text(Member(Member(message, "error"), "message"));
            callback(std::move(batch));
        }
    } else if (hover_ && number > 0 && hover_->id == number) {
        auto callback = std::move(hover_->callback);
        hover_.reset();
        if (callback)
            callback(DecodeHoverReply(message));
    } else if (definition_ && number > 0 && definition_->id == number) {
        auto callback = std::move(definition_->callback);
        definition_.reset();
        if (!callback)
            return;
        auto reply = DecodeDefinition(message);
        for (auto& location : reply.locations) {
            const auto document = FindDocument(location.path);
            if (document != documents_.end())
                location.path = document->second.path;
        }
        callback(std::move(reply));
    }
}

void LanguageServer::Impl::PublishDiagnostics(const Json& parameters)
{
    const auto& uri = Member(parameters, "uri");
    auto document = documents_.find(ToUtf8(Text(uri)));
    if (document == documents_.end()) {
        const wxString path = LocalPath(uri);
        if (path.empty())
            return;
        document = FindDocument(path);
    }
    const auto& version = Member(parameters, "version");
    const auto& entries = Member(parameters, "diagnostics");
    if (document == documents_.end() || !entries.is_array()
        || (!version.is_null() && Number(version) != document->second.version))
        return;
    if (!diagnostics_)
        return;

    std::vector<Diagnostic> diagnostics;
    diagnostics.reserve(entries.size());
    for (const auto& entry : entries) {
        const auto range = DecodeRange(Member(entry, "range"));
        auto message = MessageText(Member(entry, "message"));
        if (!range || message.empty())
            continue;
        const auto code = Text(Member(entry, "code"));
        if (!code.empty())
            message = "[" + code + "] " + message;
        diagnostics.push_back({*range, Number(Member(entry, "severity"), 1), std::move(message)});
    }
    diagnostics_(document->second.path, diagnostics);
}

void LanguageServer::Impl::Answer(const Json& id, const wxString& method, const Json& params)
{
    Json result;
    if (method == "workspace/workspaceFolders") {
        result = folders_;
    } else if (method == "workspace/configuration") {
        result = Json::array();
        for (std::size_t i = 0; i < Member(params, "items").size(); ++i)
            result.push_back(nullptr);
    } else if (method != "window/workDoneProgress/create" && method != "window/showMessageRequest") {
        Send({{"id", id}, {"error", {{"code", -32601}, {"message", "Method not supported"}}}});
        return;
    }
    Send({{"id", id}, {"result", std::move(result)}});
}

void LanguageServer::Impl::Initialize(const Json& message)
{
    const auto& result = Member(message, "result");
    const auto& capabilities = Member(result, "capabilities");
    if (!capabilities.is_object()) {
        const auto error = Text(Member(Member(message, "error"), "message"));
        Fail(command_ + " initialization failed." + (error.empty() ? wxString() : " " + error));
        return;
    }
    auto encoding = Text(Member(capabilities, "positionEncoding"));
    if (encoding.empty())
        encoding = Text(Member(result, "offsetEncoding"));
    if (!encoding.empty() && encoding != "utf-16") {
        Fail(command_ + " did not negotiate UTF-16 positions.");
        return;
    }

    const auto& sync = Member(capabilities, "textDocumentSync");
    if (sync.is_object()) {
        syncKind_ = Number(Member(sync, "change"), 0);
        openClose_ = Member(sync, "openClose") == true;
        const auto& save = Member(sync, "save");
        saveSupported_ = save == true || save.is_object();
        saveIncludesText_ = Member(save, "includeText") == true;
    } else {
        syncKind_ = Number(sync, 0);
        openClose_ = syncKind_ != 0;
    }
    triggers_ = Member(Member(capabilities, "completionProvider"), "triggerCharacters");
    const auto& hoverProvider = Member(capabilities, "hoverProvider");
    hoverSupported_ = hoverProvider == true || hoverProvider.is_object();
    const auto& definitionProvider = Member(capabilities, "definitionProvider");
    definitionSupported_ = definitionProvider == true || definitionProvider.is_object();
    if (!Notify("initialized", Json::object()))
        return;
    ready_ = true;
    for (auto& [uri, document] : documents_) {
        SendOpen(uri, document);
        if (!process_)
            return;
        auto saved = std::exchange(document.pendingSavedText, std::nullopt);
        if (saved) {
            SendSave(uri, *saved);
            if (!process_)
                return;
        }
    }
    RequestCompletion();
    RequestHover();
    RequestDefinition();
    if (ready_ && status_)
        status_(command_ + " ready");
}

LanguageServer::LanguageServer() : impl_(std::make_unique<Impl>()) {}
LanguageServer::~LanguageServer()
{
    if (impl_)
        impl_->Retire(std::move(impl_));
}

bool LanguageServer::Start(const wxString& command, const wxArrayString& arguments,
                           const wxString& rootDirectory, StatusCallback status,
                           const wxString& pythonInterpreter, DiagnosticsCallback diagnostics)
{
    Stop();
    return impl_->Start(command, arguments, rootDirectory, std::move(status), pythonInterpreter,
                         std::move(diagnostics));
}

void LanguageServer::Stop()
{
    if (impl_->IsRunning()) {
        impl_->Retire(std::move(impl_));
        impl_ = std::make_unique<Impl>();
    }
}
bool LanguageServer::HasShuttingDownProcesses() { return shuttingDownProcesses > 0; }
bool LanguageServer::IsRunning() const { return impl_->IsRunning(); }
bool LanguageServer::IsReady() const { return impl_->IsReady(); }

void LanguageServer::SetDocument(const wxString& path, const wxString& languageId,
                                 const wxString& text)
{
    impl_->SetDocument(path, languageId, text);
}

void LanguageServer::SaveDocument(const wxString& path) { impl_->SaveDocument(path); }

void LanguageServer::CloseDocument(const wxString& path) { impl_->CloseDocument(path); }

void LanguageServer::Complete(const wxString& path, int line, int utf16Column,
                              CompletionCallback callback, const wxString& triggerCharacter,
                              bool retriggerIncomplete)
{
    impl_->Complete(path, line, utf16Column, std::move(callback), triggerCharacter,
                    retriggerIncomplete);
}

void LanguageServer::CancelCompletion() { impl_->CancelCompletion(); }

void LanguageServer::Hover(const wxString& path, int line, int utf16Column, HoverCallback callback)
{
    impl_->Hover(path, line, utf16Column, std::move(callback));
}

void LanguageServer::CancelHover() { impl_->CancelHover(); }

void LanguageServer::Definition(const wxString& path, int line, int utf16Column,
                                DefinitionCallback callback)
{
    impl_->Definition(path, line, utf16Column, std::move(callback));
}

void LanguageServer::CancelDefinition() { impl_->CancelDefinition(); }
