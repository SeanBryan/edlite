// SPDX-License-Identifier: GPL-3.0-only

#include "Completion.h"

#include "LanguageIntelligence.h"

#include <wx/cursor.h>
#include <wx/filename.h>
#include <wx/settings.h>
#include <wx/tokenzr.h>
#include <wx/utils.h>
#include <wx/weakref.h>

#include <algorithm>
#include <optional>
#include <set>
#include <utility>

namespace edlite {
namespace {

constexpr int completionBufferLimit = 2 * 1024 * 1024;
constexpr int liveSymbolLimit = 64 * 1024;
constexpr std::size_t listLimit = 256;
constexpr char listSeparator = '\x1f';
constexpr char typeSeparator = '\x1e';
constexpr int firstDiagnosticIndicator = 21;
constexpr int diagnosticSeverityCount = 3;
constexpr int hoverDelayMs = 500;
constexpr int hoverRetryDelayMs = 850;
constexpr auto diagnosticMask = ((1 << diagnosticSeverityCount) - 1) << firstDiagnosticIndicator;

bool IsIndexed(Language language)
{
    return IntelligenceFor(language).localSymbols != nullptr;
}

int PrefixStart(Editor& editor, int caret)
{
    const int lineStart = editor.PositionFromLine(editor.LineFromPosition(caret));
    int start = caret;
    while (start > lineStart && IsIdentifierByte(editor.GetCharAt(start - 1)))
        --start;
    return start;
}

bool FollowsCompoundMember(Editor& editor, int position, const LanguageIntelligence& module, int typed = -1)
{
    if (position < 2)
        return false;
    return std::any_of(module.compoundMembers.begin(), module.compoundMembers.end(), [&](auto op) {
        return op.size() == 2 && (typed < 0 || op[1] == typed)
            && editor.GetCharAt(position - 1) == op[1] && editor.GetCharAt(position - 2) == op[0];
    });
}

bool FollowsMemberOperator(Editor& editor, int position)
{
    return (position > 0 && editor.GetCharAt(position - 1) == '.')
        || FollowsCompoundMember(editor, position, IntelligenceFor(editor.language));
}

std::optional<int> BytePosition(Editor& editor, CompletionPosition position)
{
    if (position.line < 0 || position.line >= editor.GetLineCount() || position.column < 0)
        return std::nullopt;
    const int start = editor.PositionFromLine(position.line);
    if (position.column == 0)
        return start;
    const int length = editor.GetLineEndPosition(position.line) - start;
    if (position.column > length)
        return std::nullopt;
    // Borrow the UTF-8 bytes for this line while the document is unchanged.
    const auto* text = reinterpret_cast<const unsigned char*>(editor.GetRangePointer(start, length));
    if (!text)
        return std::nullopt;
    int offset = 0;
    int column = 0;
    while (offset < length && column < position.column) {
        const unsigned char lead = text[offset];
        const int width = lead < 0x80 ? 1 : lead < 0xe0 ? 2 : lead < 0xf0 ? 3 : 4;
        offset += width;
        column += width == 4 ? 2 : 1;
    }
    return offset <= length && column == position.column ? std::optional<int>(start + offset) : std::nullopt;
}

bool SameLspPath(const wxString& first, const wxString& second)
{
#ifdef __WXMSW__
    return first.CmpNoCase(second) == 0;
#else
    return first == second;
#endif
}

struct ByteEdit {
    int start;
    int end;
    wxString text;
};

wxString EditorNewlines(wxString text, int mode)
{
    text.Replace("\r\n", "\n");
    text.Replace("\r", "\n");
    if (mode == wxSTC_EOL_CRLF)
        text.Replace("\n", "\r\n");
    else if (mode == wxSTC_EOL_CR)
        text.Replace("\n", "\r");
    return text;
}

std::optional<ByteEdit> ToByteEdit(Editor& editor, const CompletionRange& range,
                                  const wxString& text)
{
    const auto start = BytePosition(editor, range.start);
    const auto end = BytePosition(editor, range.end);
    if (!start || !end || *end < *start)
        return std::nullopt;
    return ByteEdit{*start, *end, text};
}

void ShowSuggestions(Editor& editor, int prefixLength, std::vector<CompletionItem> items)
{
    editor.suggestions.clear();
    editor.suggestionRevision = editor.revision;
    editor.suggestionCaret = editor.GetCurrentPos();
    std::set<wxString> labels;
    wxString menu;
    for (auto& item : items) {
        if (item.label.empty() || item.label.Find(listSeparator) != wxNOT_FOUND
            || item.label.Find(typeSeparator) != wxNOT_FOUND
            || item.label.Find('\n') != wxNOT_FOUND || item.label.Find('\r') != wxNOT_FOUND
            || !labels.insert(item.label).second)
            continue;
        if (!menu.empty())
            menu += listSeparator;
        menu += item.label;
        editor.suggestions.push_back(std::move(item));
        if (editor.suggestions.size() == listLimit)
            break;
    }
    if (!menu.empty())
        editor.AutoCompShow(prefixLength, menu);
    else if (editor.AutoCompActive())
        editor.AutoCompCancel();
}

int MatchPriority(const wxString& candidate, const wxString& prefix,
                  const wxString& foldedPrefix)
{
    if (prefix.empty() || candidate == prefix)
        return 0;
    if (candidate.StartsWith(prefix))
        return 1;
    const wxString folded = candidate.Lower();
    if (folded.StartsWith(foldedPrefix))
        return 2;
    if (folded.Contains(foldedPrefix))
        return 3;

    // Keep fuzzy matches available below ordinary prefix matches.
    auto next = foldedPrefix.begin();
    for (const auto character : folded) {
        if (character == *next && ++next == foldedPrefix.end())
            return 4;
    }
    return -1;
}

const wxString& SortKey(const CompletionItem& item)
{
    return item.sortText.empty() ? item.label : item.sortText;
}

std::vector<CompletionItem> RankSuggestions(std::vector<CompletionItem> items,
                                           const wxString& prefix)
{
    struct Match {
        int priority;
        CompletionItem* item;
    };
    std::vector<Match> matches;
    matches.reserve(items.size());
    const wxString foldedPrefix = prefix.Lower();
    for (auto& item : items) {
        const wxString& key = item.filterText.empty() ? item.label : item.filterText;
        int priority = MatchPriority(key, prefix, foldedPrefix);
        if (item.filterText.empty() && !item.insertText.empty()) {
            // Some labels include a return type or signature, unlike the insertion.
            const int insertion = MatchPriority(item.insertText, prefix, foldedPrefix);
            if (insertion >= 0 && (priority < 0 || insertion < priority))
                priority = insertion;
        }
        if (priority >= 0)
            matches.push_back({priority, &item});
    }
    std::stable_sort(matches.begin(), matches.end(), [](const auto& a, const auto& b) {
        if (a.priority != b.priority)
            return a.priority < b.priority;
        return SortKey(*a.item) < SortKey(*b.item);
    });
    std::vector<CompletionItem> ranked;
    ranked.reserve(matches.size());
    for (const auto& match : matches)
        ranked.push_back(std::move(*match.item));
    return ranked;
}

wxString ShortenDocumentedSignature(wxString text)
{
    // Pyrefly puts a signature in the first fenced block. Preserve room for
    // accompanying documentation even when the type signature has overloads.
    if (!text.StartsWith("```"))
        return text;
    const auto firstLineEnd = text.find('\n');
    if (firstLineEnd == wxString::npos)
        return text;
    const auto closeFence = text.find("\n```", firstLineEnd);
    if (closeFence == wxString::npos)
        return text;
    const auto docsStart = text.find('\n', closeFence + 1);
    if (docsStart == wxString::npos || text.Mid(docsStart + 1).Trim().Trim(false).empty())
        return text;

    auto end = std::min(firstLineEnd + 480, closeFence);
    for (auto lineEnd = firstLineEnd, lines = std::size_t{0}; lines < 7; ++lines) {
        lineEnd = text.find('\n', lineEnd + 1);
        if (lineEnd >= end)
            break;
        if (lines == 6)
            end = lineEnd;
    }
    if (end < closeFence)
        return text.Left(end) + "\n..." + text.Mid(closeFence);
    return text;
}

wxString FormatCallTip(wxString text)
{
    constexpr std::size_t maxLines = 22;
    constexpr std::size_t maxWidth = 90;
    text.Replace("\r\n", "\n");
    text.Replace("\r", "\n");
    text.Replace("\t", "    ");
    // Scintilla interprets these two control characters as arrow buttons.
    text.Replace("\x01", "");
    text.Replace("\x02", "");
    text = ShortenDocumentedSignature(std::move(text));
    wxStringTokenizer lines(text, "\n", wxTOKEN_RET_EMPTY_ALL);
    wxString result;
    std::size_t used = 0;
    const auto append = [&result, &used](const wxString& line) {
        if (used++)
            result += '\n';
        result += line;
    };
    while (lines.HasMoreTokens() && used < maxLines) {
        wxString line = lines.GetNextToken();
        if (wxString(line).Trim(false).StartsWith("```"))
            continue;
        while (line.length() > maxWidth && used < maxLines) {
            const wxString width = line.Left(maxWidth);
            const int space = width.Find(' ', true);
            const auto wrap = space < 24 ? maxWidth : static_cast<std::size_t>(space);
            append(line.Left(wrap));
            line = line.Mid(wrap).Trim(false);
        }
        if (used < maxLines)
            append(line);
        else if (!line.empty())
            return result + "\n...";
    }
    if (lines.HasMoreTokens())
        result += "\n...";
    return result.Trim().Trim(false);
}

}  // namespace

Editor::Editor(wxWindow* parent, const Settings& settings)
    : wxStyledTextCtrl(parent, wxID_ANY)
{
    SetCodePage(wxSTC_CP_UTF8);
    SetTabWidth(4);
    SetIndent(4);
    SetUseTabs(false);
#ifdef __WXMSW__
    SetEOLMode(wxSTC_EOL_CRLF);
#else
    SetEOLMode(wxSTC_EOL_LF);
#endif
    SetMarginType(0, wxSTC_MARGIN_NUMBER);
    SetMarginWidth(1, 0);
    SetMarginWidth(2, 0);
    AutoCompSetSeparator(listSeparator);
    AutoCompSetTypeSeparator(typeSeparator);
    AutoCompSetOrder(wxSTC_ORDER_CUSTOM);
    AutoCompSetMaxHeight(11);
    const wxColour colors[diagnosticSeverityCount] = {
        wxColour(216, 52, 62), wxColour(177, 107, 0), wxColour(42, 111, 178)
    };
    for (int i = 0; i < diagnosticSeverityCount; ++i) {
        IndicatorSetStyle(firstDiagnosticIndicator + i, wxSTC_INDIC_SQUIGGLE);
        IndicatorSetForeground(firstDiagnosticIndicator + i, colors[i]);
        IndicatorSetUnder(firstDiagnosticIndicator + i, true);
    }
    ApplyAppearance(settings);
    Bind(wxEVT_STC_MODIFIED, [this](wxStyledTextEvent& event) {
        if (event.GetModificationType() & (wxSTC_MOD_INSERTTEXT | wxSTC_MOD_DELETETEXT))
            ++revision;
        event.Skip();
    });
    Bind(wxEVT_STC_STYLENEEDED, [this](wxStyledTextEvent& event) {
        if (language == Language::Csv)
            StyleCsv(*this, event.GetPosition());
    });
}

void Editor::ApplyAppearance(const Settings& settings)
{
    const auto* symbols = IntelligenceFor(language).localSymbols;
    AutoCompSetIgnoreCase(symbols && symbols->ignoreCase);
    ConfigureHighlighting(*this, language, settings.font, settings.colors, true);
    SetMarginWidth(0, TextWidth(wxSTC_STYLE_LINENUMBER, " 999999"));
}

std::optional<int> Editor::PositionFromLsp(CompletionPosition position)
{
    return BytePosition(*this, position);
}

void Editor::ShowDiagnostics(const std::vector<Diagnostic>& diagnostics)
{
    ClearDiagnostics();
    const int previous = GetIndicatorCurrent();
    for (const auto& diagnostic : diagnostics) {
        const auto start = BytePosition(*this, diagnostic.range.start);
        const auto end = BytePosition(*this, diagnostic.range.end);
        if (!start || !end || *end < *start)
            continue;
        int first = *start;
        int last = *end;
        // Put a visible mark at diagnostics with a zero-width range.
        if (first == last) {
            if (last < GetLineEndPosition(diagnostic.range.end.line))
                last = PositionAfter(last);
            else if (first > PositionFromLine(diagnostic.range.start.line))
                first = PositionBefore(first);
        }
        const int severity = std::clamp(diagnostic.severity, 1, diagnosticSeverityCount);
        if (first < last) {
            SetIndicatorCurrent(firstDiagnosticIndicator + severity - 1);
            IndicatorFillRange(first, last - first);
            diagnosticMarks_.push_back({first, last, severity, diagnostic.message});
        }
    }
    SetIndicatorCurrent(previous);
    std::stable_sort(diagnosticMarks_.begin(), diagnosticMarks_.end(), [](const auto& a, const auto& b) {
        return a.start < b.start;
    });
}

void Editor::ClearDiagnostics()
{
    if (diagnosticMarks_.empty())
        return;
    const int previous = GetIndicatorCurrent();
    for (int i = 0; i < diagnosticSeverityCount; ++i) {
        SetIndicatorCurrent(firstDiagnosticIndicator + i);
        IndicatorClearRange(0, GetLength());
    }
    SetIndicatorCurrent(previous);
    diagnosticMarks_.clear();
}

std::optional<HoverRange> Editor::HoverRangeAt(int position)
{
    if (position < 0 || position >= GetLength())
        return std::nullopt;

    const DiagnosticMark* best = nullptr;
    if (!diagnosticMarks_.empty() && (IndicatorAllOnFor(position) & diagnosticMask)) {
        for (const auto& mark : diagnosticMarks_) {
            if (mark.start <= position && position < mark.end && (!best || mark.severity < best->severity))
                best = &mark;
        }
    }
    const int character = GetCharAt(position);
    const wxString diagnostic = best ? best->message : wxString();
    if (character == ' ' || character == '\t' || character == '\r' || character == '\n')
        return best ? std::optional<HoverRange>(HoverRange{best->start, best->end, diagnostic}) : std::nullopt;
    if (!IsIdentifierByte(character))
        return HoverRange{position, PositionAfter(position), diagnostic};

    // Scintilla positions count UTF-8 bytes. Use the full identifier so that
    // moving from one glyph to another doesn't reset the dwell timer.
    const int lineEnd = GetLineEndPosition(LineFromPosition(position));
    int end = PositionAfter(position);
    while (end < lineEnd && IsIdentifierByte(GetCharAt(end)))
        ++end;
    return HoverRange{PrefixStart(*this, position), end, diagnostic};
}

Completion::Completion(const Settings& settings) : settings_(settings)
{
    typing_.SetOwner(&timers_);
    syncing_.SetOwner(&timers_);
    hovering_.SetOwner(&timers_);
    timers_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) {
        if (settings_.automaticCompletion && editor_ && editor_->GetCurrentPos() == requestedCaret_
            && editor_->HasFocus())
            Request(false, trigger_);
    }, typing_.GetId());
    timers_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { SyncDocument(); }, syncing_.GetId());
    timers_.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { ShowHover(); }, hovering_.GetId());
}

Completion::~Completion()
{
    // The frame normally stops the sessions while its editors are alive. An
    // exceptional teardown must still never visit an already-destroyed tab.
    editor_ = nullptr;
    for (auto& session : sessions_)
        session.documents.clear();
    StopAll();
}

void Completion::SetProject(const wxString& folder)
{
    if (folder_ == folder)
        return;
    StopAll();
    folder_ = folder;
    workspaceTrusted_ = false;
}

void Completion::SetWorkspaceTrusted(bool trusted)
{
    if (workspaceTrusted_ == trusted)
        return;
    if (!trusted)
        StopAll();
    workspaceTrusted_ = trusted;
}

void Completion::StopSession(ServerSession& session)
{
    for (const auto& document : session.documents)
        document.editor->ClearDiagnostics();
    session.documents.clear();
    session.server.Stop();
}

void Completion::StopAll()
{
    Cancel();
    syncing_.Stop();
    activeSession_ = nullptr;
    for (auto& session : sessions_)
        StopSession(session);
    sessions_.clear();
    if (!symbolRoot_.empty()) {
        symbols_.Schedule({});
        symbolRoot_.clear();
    }
}

void Completion::Activate(Editor* editor)
{
    if (editor_ != editor) {
        SyncDocument();
        Cancel();
        syncing_.Stop();
        editor_ = editor;
    }
    SelectSession();
    if (auto* session = Session(); session && StartServer(*session))
        SyncDocument();
    UpdateSymbols();
}

void Completion::Forget(Editor& editor)
{
    if (editor_ == &editor) {
        Cancel();
        syncing_.Stop();
        editor_ = nullptr;
        activeSession_ = nullptr;
    }
    editor.ClearDiagnostics();
    for (auto& session : sessions_) {
        auto& documents = session.documents;
        const auto found = std::find_if(documents.begin(), documents.end(),
            [&editor](const auto& document) { return document.editor == &editor; });
        if (found == documents.end())
            continue;
        documents.erase(found);
        session.server.CloseDocument(editor.path);
    }
}

void Completion::Saved(Editor& editor)
{
    if (&editor == editor_) {
        SelectSession();
        if (auto* session = Session(); session && StartServer(*session)) {
            SyncDocument();
            session->server.SaveDocument(editor.path);
        }
    } else {
        // Closing an inactive modified tab can save it while a different
        // editor owns the current completion session.
        for (auto& session : sessions_) {
            if (std::any_of(session.documents.begin(), session.documents.end(),
                    [&editor](const auto& document) { return document.editor == &editor; })) {
                SyncDocument(session, editor);
                session.server.SaveDocument(editor.path);
            }
        }
    }
    if (IsIndexed(editor.language) && &editor == editor_)
        UpdateSymbols(true);
}

void Completion::SettingsChanged()
{
    StopAll();
    SelectSession();
    UpdateSymbols();
    if (auto* session = Session(); session && StartServer(*session))
        SyncDocument();
}

void Completion::RetryUnavailableServers()
{
    SelectSession();
    UpdateSymbols();
    if (auto* session = Session(); session && !session->server.IsRunning()) {
        session->attempted = false;
        if (StartServer(*session))
            SyncDocument();
    }
}

void Completion::UpdateSymbols(bool refresh)
{
    if (!workspaceTrusted_ || !editor_ || !IsIndexed(editor_->language))
        return;
    const auto root = editor_->path.empty() ? folder_ : RootForEditor(*editor_);
    if (!root.empty() && (refresh || !SameLspPath(root, symbolRoot_)) && symbols_.Schedule(root, &settings_))
        symbolRoot_ = root;
}

const ServerSettings* Completion::ServerConfig(Language language) const noexcept
{
    const auto config = IntelligenceFor(language).server;
    return config ? &(settings_.*config) : nullptr;
}

wxString Completion::RootForEditor(const Editor& editor) const
{
    wxFileName file(editor.path);
    wxFileName relative(file);
    if (!folder_.empty() && relative.MakeRelativeTo(folder_) && relative.IsRelative()) {
        const wxString name = relative.GetFullPath();
        if (name != ".." && !name.StartsWith(".." + wxString(wxFileName::GetPathSeparator())))
            return folder_;
    }
    return file.GetPath();
}

void Completion::SelectSession()
{
    activeSession_ = nullptr;
    if (!workspaceTrusted_ || !editor_ || editor_->path.empty()
        || editor_->GetLength() > completionBufferLimit)
        return;
    const auto* config = ServerConfig(editor_->language);
    if (!config || !config->enabled || config->executable.empty())
        return;
    const wxString root = RootForEditor(*editor_);
    const auto found = std::find_if(sessions_.begin(), sessions_.end(), [&](const auto& session) {
        return session.language == editor_->language && session.root == root;
    });
    if (found != sessions_.end()) {
        // Retain recently used standalone roots when the user switches tabs.
        sessions_.splice(sessions_.end(), sessions_, found);
    } else {
        constexpr std::size_t maxSessions = 8;
        if (sessions_.size() >= maxSessions) {
            StopSession(sessions_.front());
            sessions_.pop_front();
        }
        auto& session = sessions_.emplace_back();
        session.root = root;
        session.language = editor_->language;
    }
    activeSession_ = &sessions_.back();
}

bool Completion::StartServer(ServerSession& session)
{
    if (!workspaceTrusted_ || !editor_ || editor_->path.empty() || editor_->GetLength() > completionBufferLimit)
        return false;
    if (session.server.IsRunning())
        return true;
    if (session.attempted)
        return false;
    const auto* config = ServerConfig(session.language);
    session.attempted = true;
    if (!config || !config->enabled || config->executable.empty()) {
        session.status = "Language server disabled";
        return false;
    }

    session.documents.clear();
    const auto& module = IntelligenceFor(session.language);
    wxArrayString arguments = config->ArgumentList();
    if (module.configureArguments)
        module.configureArguments(settings_, arguments);
    return session.server.Start(config->executable, arguments, session.root,
        [&session](const wxString& message) { session.status = message; },
        module.interpreter ? settings_.*module.interpreter : wxString(),
        [this, &session](const wxString& path, const auto& entries) {
            ShowDiagnostics(session, path, entries);
        });
}

void Completion::SyncDocument()
{
    if (auto* session = Session(); session && editor_)
        SyncDocument(*session, *editor_);
}

void Completion::SyncDocument(ServerSession& session, Editor& editor)
{
    const auto id = IntelligenceFor(editor.language).documentId;
    if (!id || !session.server.IsRunning() || editor.GetLength() > completionBufferLimit)
        return;
    auto& documents = session.documents;
    const auto match = std::find_if(documents.begin(), documents.end(),
        [&editor](const auto& document) { return document.editor == &editor; });
    if (match != documents.end() && match->path == editor.path && match->revision == editor.revision)
        return;

    SyncedDocument snapshot{&editor, editor.path, editor.revision};
    if (match == documents.end())
        documents.push_back(std::move(snapshot));
    else
        *match = std::move(snapshot);
    session.server.SetDocument(editor.path, id(editor.path), editor.GetText());
}

void Completion::ShowDiagnostics(ServerSession& session, const wxString& path,
                                 const std::vector<Diagnostic>& diagnostics)
{
    for (const auto& document : session.documents) {
        auto& editor = *document.editor;
        // An edit can precede the next debounced didChange message.
        if (document.path == path && editor.path == path && editor.revision == document.revision) {
            editor.ShowDiagnostics(diagnostics);
            if (hover_ && &editor == editor_)
                RefreshHover(editor);
        }
    }
}

void Completion::CancelHover()
{
    hovering_.Stop();
    const bool closeTip = hover_ && hover_->visible && editor_ && editor_->CallTipActive();
    hover_.reset();
    ++hoverGeneration_;
    if (closeTip)
        editor_->CallTipCancel();
    if (auto* session = Session())
        session->server.CancelHover();
}

namespace {

int CharacterAtPoint(Editor& editor, wxPoint point)
{
    // wx mouse coordinates already refer to the stock cursor's hotspot. Some
    // themes place the I-beam hotspot at its top-left instead of its center.
    static const bool cornerHotspot = wxCursor(wxCURSOR_IBEAM).GetHotSpot() == wxPoint(0, 0);
    if (cornerHotspot) {
        const int width = wxSystemSettings::GetMetric(wxSYS_CURSOR_X, &editor);
        const int height = wxSystemSettings::GetMetric(wxSYS_CURSOR_Y, &editor);
        if (width > 0 && height > 0) {
            const double scale = editor.GetContentScaleFactor();
            point.x += static_cast<int>(width / (2 * scale));
            point.y += static_cast<int>(height / (2 * scale));
        }
    }

    const auto area = editor.GetClientRect();
    const int margin = editor.GetMarginWidth(0);
    const auto glyphAt = [&editor, area, margin, point](int x) {
        if (x < margin || !area.Contains(x, point.y))
            return -1;
        const int position = editor.CharPositionFromPointClose(x, point.y);
        return position < editor.GetLength() ? position : -1;
    };
    if (point.x < margin || !area.Contains(point.x, point.y))
        return -1;
    const int position = glyphAt(point.x);
    if (position >= 0) {
        const int character = editor.GetCharAt(position);
        if ((character != ' ' && character != '\t' && character != '\r' && character != '\n')
            || (editor.IndicatorAllOnFor(position) & diagnosticMask))
            return position;
    }

    // Cover the I-beam stem at a glyph edge without looking on other rows.
    const int reach = editor.FromDIP(2);
    for (int distance = 1; distance <= reach; ++distance) {
        for (int x : {point.x - distance, point.x + distance}) {
            const int nearby = glyphAt(x);
            if (nearby >= 0 && IsIdentifierByte(editor.GetCharAt(nearby)))
                return nearby;
        }
    }
    return position;
}

int PointerCharacter(Editor& editor)
{
    const auto mouse = wxGetMouseState();
    if (mouse.LeftIsDown() || mouse.MiddleIsDown() || mouse.RightIsDown())
        return -1;
    const auto point = mouse.GetPosition();
    auto* window = wxFindWindowAtPoint(point);
    return window == &editor || (window && editor.IsDescendant(window))
        ? CharacterAtPoint(editor, editor.ScreenToClient(point)) : -1;
}

}  // namespace

bool Completion::HoverAllowed(Editor& editor) const
{
    return &editor == editor_ && Session()
        && editor.IsShownOnScreen() && !editor.AutoCompActive();
}

void Completion::TrackHover(Editor& editor, const wxMouseEvent& event)
{
    if (event.Dragging()) {
        LeaveHover(editor);
        return;
    }
    if (&editor == editor_ && Session())
        TrackHoverAt(editor, CharacterAtPoint(editor, event.GetPosition()));
}

void Completion::RefreshHover(Editor& editor)
{
    if (&editor == editor_ && Session())
        TrackHoverAt(editor, PointerCharacter(editor));
}

void Completion::TrackHoverAt(Editor& editor, int position)
{
    if (!HoverAllowed(editor)) {
        if (hover_)
            CancelHover();
        return;
    }
    if (hover_ && hover_->inspectPosition >= 0
        && (hover_->pending || hovering_.IsRunning() || editor.CallTipActive()))
        return;

    auto range = editor.HoverRangeAt(position);
    if (range && hover_ && *range == hover_->range) {
        // Motion within a token should keep an existing dwell or request.
        // A different glyph can start another dwell after an empty response.
        const bool keepTarget = hovering_.IsRunning() || hover_->pending
            || (hover_->visible ? editor.CallTipActive() : hover_->position == position);
        if (keepTarget) {
            hover_->position = position;
            return;
        }
    }
    if (hover_)
        CancelHover();
    if (!range)
        return;
    hover_ = HoverTarget{std::move(*range), position};
    hovering_.StartOnce(hoverDelayMs);
}

bool Completion::HoverStillValid(Editor& editor)
{
    if (!hover_ || !HoverAllowed(editor))
        return false;
    if (hover_->inspectPosition >= 0)
        return editor.GetSelectionStart() == hover_->inspectPosition;
    const int position = PointerCharacter(editor);
    const auto range = editor.HoverRangeAt(position);
    if (!range || !(*range == hover_->range))
        return false;
    hover_->position = position;
    return true;
}

void Completion::InspectSymbol()
{
    if (!editor_ || !Session())
        return;
    if (editor_->AutoCompActive())
        editor_->AutoCompCancel();
    CancelHover();
    const int selectionStart = editor_->GetSelectionStart();
    int position = selectionStart;
    // When the caret is just past an identifier, inspect the last glyph.
    if (editor_->GetSelectionEmpty() && position > 0
        && (position == editor_->GetLength() || !IsIdentifierByte(editor_->GetCharAt(position)))) {
        const int previous = editor_->PositionBefore(position);
        if (IsIdentifierByte(editor_->GetCharAt(previous)))
            position = previous;
    }
    if (auto range = editor_->HoverRangeAt(position)) {
        hover_ = HoverTarget{std::move(*range), position, selectionStart};
        ShowHover();
    }
}

void Completion::ShowHover()
{
    auto* target = editor_;
    if (!target || !HoverAllowed(*target))
        return;
    if (!hover_) {
        // Editing invalidates the old symbol even if the mouse stays parked.
        // The timer has already waited for the edit to settle.
        RefreshHover(*target);
        hovering_.Stop();
    }
    if (!HoverStillValid(*target)) {
        CancelHover();
        return;
    }
    if (hover_->pending)
        return;
    const auto generation = hoverGeneration_;
    if (!hover_->range.diagnostic.empty() && !target->CallTipActive())
        ShowHoverTip(*target, hover_->range.diagnostic);
    auto* session = Session();
    const bool started = session && StartServer(*session);
    if (generation != hoverGeneration_)
        return;
    if (!started) {
        if (hover_->inspectPosition >= 0 && hover_->range.diagnostic.empty()) {
            if (target->path.empty())
                ShowHoverTip(*target, "Save this file to inspect its symbols.");
            else if (target->GetLength() > completionBufferLimit)
                ShowHoverTip(*target, "This file exceeds the size limit for language analysis.");
            else
                ShowHoverTip(*target, session ? session->status : wxString("Language server unavailable"));
        }
        return;
    }
    SyncDocument();
    if (generation == hoverGeneration_)
        RequestHover(*target, hover_->position, !hover_->retried);
}

void Completion::RequestHover(Editor& editor, int position, bool firstPosition)
{
    const int line = editor.LineFromPosition(position);
    const int column = Utf16Length(editor.GetTextRange(editor.PositionFromLine(line), position));
    const auto revision = editor.revision;
    const auto path = editor.path;
    const auto generation = hoverGeneration_;
    auto* target = &editor;
    hover_->pending = true;
    auto* session = Session();
    if (!session) {
        hover_->pending = false;
        return;
    }
    session->server.Hover(path, line, column,
        [this, target, position, revision, path, generation, firstPosition](HoverReply reply) {
            if (editor_ != target || generation != hoverGeneration_)
                return;
            if (target->revision != revision || target->path != path || !HoverStillValid(*target)) {
                CancelHover();
                return;
            }
            hover_->pending = false;
            if (!reply.text.empty()) {
                if (!hover_->range.diagnostic.empty())
                    reply.text += "\n\n" + hover_->range.diagnostic;
                ShowHoverTip(*target, std::move(reply.text));
                return;
            }
            const auto& range = hover_->range;
            const int alternate = position == range.start ? target->PositionAfter(position) : range.start;
            if (firstPosition && !reply.retryable && alternate < range.end) {
                RequestHover(*target, alternate, false);
            } else if (!hover_->retried) {
                // Imports may still be resolving. Retry once after a short pause.
                hover_->retried = true;
                hovering_.StartOnce(hoverRetryDelayMs);
            } else if (hover_->inspectPosition >= 0 && range.diagnostic.empty()) {
                ShowHoverTip(*target, "The language server returned no information for this symbol.");
            }
        });
}

void Completion::ShowHoverTip(Editor& editor, wxString text)
{
    text = FormatCallTip(std::move(text));
    if (text.empty())
        return;
    hover_->visible = true;
    editor.CallTipShow(hover_->position, text);
}

void Completion::LeaveHover(Editor& editor)
{
    if (&editor == editor_ && hover_ && hover_->inspectPosition < 0)
        CancelHover();
}

void Completion::Cancel()
{
    typing_.Stop();
    requestedCaret_ = -1;
    incomplete_.reset();
    if (editor_ && editor_->AutoCompActive())
        editor_->AutoCompCancel();
    CancelHover();
    cached_.reset();
    if (auto* session = Session()) {
        session->server.CancelCompletion();
        session->server.CancelDefinition();
    }
}

void Completion::CharacterAdded(Editor& editor, int character)
{
    if (&editor != editor_)
        return;
    if (!settings_.automaticCompletion || (!Session() && !IsIndexed(editor.language)))
        return;
    typing_.Stop();
    trigger_.clear();
    const auto& module = IntelligenceFor(editor.language);
    const bool single = character >= 0 && character < 128
        && module.triggers.find(static_cast<char>(character)) != std::string_view::npos;
    if (single || FollowsCompoundMember(editor, editor.GetCurrentPos(), module, character))
        trigger_ += static_cast<wxChar>(character);
    requestedCaret_ = editor.GetCurrentPos();
    if (!trigger_.empty() || IsIdentifierByte(character))
        typing_.StartOnce(settings_.completionDelayMs);
}

void Completion::TextChanged(Editor& editor)
{
    editor.ClearDiagnostics();
    if (&editor != editor_)
        return;
    if (editor.AutoCompActive())
        editor.AutoCompCancel();
    CancelHover();
    if (auto* session = Session()) {
        session->server.CancelCompletion();
        syncing_.StartOnce(220);
        session->server.CancelDefinition();
        hovering_.StartOnce(hoverDelayMs);
    }
}

void Completion::CaretChanged(Editor& editor)
{
    if (editor.AutoCompActive()
        && (editor.suggestionCaret != editor.GetCurrentPos() || !editor.GetSelectionEmpty()))
        editor.AutoCompCancel();
    if (&editor == editor_ && requestedCaret_ != -1
        && (requestedCaret_ != editor.GetCurrentPos() || !editor.GetSelectionEmpty())) {
        typing_.Stop();
        requestedCaret_ = -1;
        incomplete_.reset();
        if (auto* session = Session())
            session->server.CancelCompletion();
    }
}

void Completion::Request()
{
    Request(true, {});
}

bool Completion::ShowCachedSuggestions(Editor& editor, int start, int caret, const wxString& prefix)
{
    if (!cached_ || cached_->prefixStart != start || caret <= cached_->caret
        || !prefix.StartsWith(cached_->prefix))
        return false;
    const int trailing = caret - cached_->caret;
    // A plain identifier append is the only edit for which this list remains
    // complete and its original server ranges can be adjusted mechanically.
    if (editor.revision - cached_->revision != static_cast<unsigned long>(trailing))
        return false;
    for (int i = cached_->caret; i < caret; ++i) {
        const int character = editor.GetCharAt(i);
        if (character >= 128 || !IsIdentifierByte(character))
            return false;
    }
    auto matches = RankSuggestions(cached_->items, prefix);
    if (matches.empty())
        return false;
    const int line = editor.LineFromPosition(caret);
    const int column = cached_->column;
    for (auto& item : matches) {
        if (item.range) {
            auto& range = *item.range;
            if (range.start.line != line || range.end.line != line
                || range.start.column > column || range.end.column < column)
                return false;
            range.end.column += trailing;
        }
        for (auto& edit : item.additionalEdits) {
            auto& range = edit.range;
            if (range.start.line == line && range.start.column >= column) {
                range.start.column += trailing;
                if (range.end.line == line)
                    range.end.column += trailing;
            } else if (range.end.line > line || (range.end.line == line && range.end.column > column)) {
                if (range.start.line <= line)
                    return false;
            }
        }
    }
    requestedCaret_ = caret;
    ShowSuggestions(editor, 0, std::move(matches));
    return true;
}

void Completion::RequestDefinition(const std::vector<Editor*>& workspaceEditors,
                                   LanguageServer::DefinitionCallback callback)
{
    auto* target = editor_;
    auto* session = Session();
    if (!target || !session || !StartServer(*session)) {
        callback({{}, "Trust this folder and enable a language server for the active file."});
        return;
    }
    for (auto* editor : workspaceEditors) {
        if (editor && editor != target && !editor->path.empty() && editor->language == session->language
            && SameLspPath(RootForEditor(*editor), session->root))
            SyncDocument(*session, *editor);
    }
    SyncDocument();
    if (!session->server.IsRunning()) {
        callback({{}, "The language server stopped while synchronizing the open buffers."});
        return;
    }
    const wxWeakRef<Editor> targetRef(target);
    const auto revision = target->revision;
    const auto path = target->path;
    const int caret = target->GetCurrentPos();
    const int line = target->LineFromPosition(caret);
    const int column = Utf16Length(target->GetTextRange(target->PositionFromLine(line), caret));
    session->server.Definition(path, line, column,
        [this, targetRef, session, revision, path, caret, callback = std::move(callback)](DefinitionReply reply) {
            const auto* origin = targetRef.get();
            if (!origin || editor_ != origin || origin->revision != revision || origin->path != path
                || origin->GetCurrentPos() != caret || Session() != session)
                return;
            callback(std::move(reply));
        });
}

void Completion::Request(bool manual, const wxString& trigger)
{
    if (!editor_ || !editor_->GetSelectionEmpty())
        return;
    if (manual)
        typing_.Stop();
    const int caret = editor_->GetCurrentPos();
    const int prefixStart = PrefixStart(*editor_, caret);
    const wxString prefix = editor_->GetTextRange(prefixStart, caret);
    const bool member = Session() && FollowsMemberOperator(*editor_, prefixStart);
    if (!manual && trigger.empty() && prefix.length() < (member ? 1u : 2u))
        return;

    if (IsIndexed(editor_->language)) {
        if (!workspaceTrusted_ && !symbolRoot_.empty())
            return;
        const wxString text = editor_->GetLength() <= liveSymbolLimit ? editor_->GetText() : wxString();
        std::vector<CompletionItem> items;
        for (const auto& symbol : symbols_.Complete(editor_->language, prefix, text))
            items.push_back({symbol, symbol, {}, {}, std::nullopt, {}, {}});
        ShowSuggestions(*editor_, caret - prefixStart, std::move(items));
        return;
    }

    auto* session = Session();
    if (!session || !StartServer(*session))
        return;
    CancelHover();
    if (!manual && trigger.empty() && ShowCachedSuggestions(*editor_, prefixStart, caret, prefix))
        return;
    cached_.reset();
    SyncDocument();
    const int line = editor_->LineFromPosition(caret);
    const int start = editor_->PositionFromLine(line);
    const int column = Utf16Length(editor_->GetTextRange(start, caret));
    Editor* target = editor_;
    const auto revision = target->revision;
    const wxString path = target->path;
    const bool retrigger = !manual && trigger.empty() && incomplete_
        && incomplete_->prefixStart == prefixStart && prefix.length() > incomplete_->prefix.length()
        && prefix.StartsWith(incomplete_->prefix)
        && revision - incomplete_->revision == prefix.length() - incomplete_->prefix.length();
    if (!retrigger)
        incomplete_.reset();
    requestedCaret_ = caret;
    session->server.Complete(path, line, column,
        [this, target, revision, path, caret, column, prefixStart, prefix, manual, session](CompletionBatch batch) {
            if (editor_ != target || target->revision != revision || target->path != path
                || !target->HasFocus() || !target->GetSelectionEmpty()
                || target->GetCurrentPos() != caret)
                return;
            if (batch.incomplete)
                incomplete_ = IncompleteList{prefixStart, prefix, revision};
            else
                incomplete_.reset();

            if (!batch.incomplete && batch.error.empty() && !batch.items.empty() && batch.items.size() <= 4096)
                cached_ = CachedCompletions{prefixStart, caret, column, revision, prefix, batch.items};
            const auto& module = IntelligenceFor(target->language);
            if (const auto* status = module.replyStatusPrefix) {
                if (!batch.error.empty())
                    session->status = status + batch.error.BeforeFirst('\n').Left(160);
                else if (manual && batch.items.empty())
                    session->status = wxString(status) + "No suggestions at this position";
                else
                    session->status = wxString(status) + "ready";
            }
            if (!module.serverRanksSuggestions)
                batch.items = RankSuggestions(std::move(batch.items), prefix);
            ShowSuggestions(*target, 0, std::move(batch.items));
            if (!module.serverRanksSuggestions && !target->AutoCompActive())
                RefreshHover(*target);
        }, trigger, retrigger);
}

void Completion::Select(Editor& editor, wxStyledTextEvent& event)
{
    if (editor.suggestionRevision != editor.revision
        || editor.suggestionCaret != editor.GetCurrentPos() || !editor.GetSelectionEmpty()) {
        editor.AutoCompCancel();
        return;
    }
    const auto item = std::find_if(editor.suggestions.begin(), editor.suggestions.end(),
        [&event](const CompletionItem& suggestion) { return suggestion.label == event.GetString(); });
    if (item == editor.suggestions.end()) {
        editor.AutoCompCancel();
        return;
    }

    const int caret = editor.GetCurrentPos();
    ByteEdit mainEdit{PrefixStart(editor, caret), caret, item->insertText};
    if (item->range) {
        auto supplied = ToByteEdit(editor, *item->range, item->insertText);
        if (!supplied) {
            editor.AutoCompCancel();
            return;
        }
        mainEdit = std::move(*supplied);
    }

    // Apply offsets in descending order so earlier offsets remain valid.
    std::vector<ByteEdit> edits;
    edits.push_back(mainEdit);
    for (const auto& edit : item->additionalEdits) {
        const auto converted = ToByteEdit(editor, edit.range, edit.text);
        if (converted)
            edits.push_back(*converted);
    }
    std::stable_sort(edits.begin(), edits.end(),
        [](const auto& a, const auto& b) { return a.start > b.start; });
    for (std::size_t i = 1; i < edits.size(); ++i) {
        if (edits[i].end > edits[i - 1].start || edits[i].start == edits[i - 1].start) {
            edits = {mainEdit};
            break;
        }
    }

    editor.AutoCompCancel();
    editor.BeginUndoAction();
    int newCaret = mainEdit.start;
    for (const auto& edit : edits) {
        editor.SetTargetStart(edit.start);
        editor.SetTargetEnd(edit.end);
        const int inserted = editor.ReplaceTarget(EditorNewlines(edit.text, editor.GetEOLMode()));
        if (edit.start == mainEdit.start)
            newCaret += inserted;
        else if (edit.start < mainEdit.start)
            newCaret += inserted - (edit.end - edit.start);
    }
    editor.EndUndoAction();
    editor.GotoPos(newCaret);
    SyncDocument();
}

wxString Completion::Status() const
{
    if (!editor_)
        return {};
    if (const auto* config = ServerConfig(editor_->language)) {
        if (!config->enabled || config->executable.empty())
            return "Language server disabled";
        if (!workspaceTrusted_)
            return "Language servers disabled in untrusted folders";
        if (editor_->GetLength() > completionBufferLimit)
            return "File exceeds the language-server buffer limit";
        if (auto* session = Session())
            return session->status;
    }
    if (IsIndexed(editor_->language))
        return workspaceTrusted_ ? "Project symbols" : "Current file symbols";
    return {};
}

}  // namespace edlite
