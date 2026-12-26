// SPDX-License-Identifier: GPL-3.0-only

#include "Minimap.h"

#include <wx/settings.h>

#include <algorithm>

namespace edlite {
namespace {

constexpr int previewLines = 4096;
constexpr int previewBytes = 512 * 1024;
constexpr int viewportMarker = 0;
constexpr int viewportDelayMs = 25;
constexpr auto backgroundIndex = static_cast<std::size_t>(ColorRole::Background);

wxColour Blend(wxColour background, wxColour foreground, int percent)
{
    const auto channel = [percent](int back, int front) {
        return (back * (100 - percent) + front * percent + 50) / 100;
    };
    return wxColour(channel(background.Red(), foreground.Red()),
                    channel(background.Green(), foreground.Green()),
                    channel(background.Blue(), foreground.Blue()));
}

struct Slice {
    int firstLine;
    int start;
    int end;
};

Slice PreviewSlice(Editor& editor, int visibleLine)
{
    const int lines = editor.GetLineCount();
    const int length = editor.GetLength();
    const int visibleStart = editor.PositionFromLine(visibleLine);
    int first = std::clamp(visibleLine - previewLines / 2, 0, std::max(0, lines - previewLines));
    int start = editor.PositionFromLine(first);
    if (visibleStart - start > previewBytes / 2) {
        // Leave room after the visible line, even when preceding lines are long.
        first = std::min(visibleLine, editor.LineFromPosition(visibleStart - previewBytes / 2) + 1);
        start = editor.PositionFromLine(first);
    }
    const int followingLine = first + std::min(previewLines, lines - first);
    int end = followingLine == lines ? length : editor.PositionFromLine(followingLine);
    const int byteLimit = start + std::min(previewBytes, length - start);
    if (end > byteLimit) {
        const int wholeLine = editor.PositionFromLine(editor.LineFromPosition(byteLimit));
        // Keep whole lines when possible. Clip a very long line at a UTF-8 boundary.
        end = wholeLine > visibleStart ? wholeLine
                                       : editor.PositionBefore(editor.PositionAfter(byteLimit));
    }
    return {first, start, end};
}

}  // namespace

Minimap::Minimap(wxWindow* parent, const Settings& settings)
    : wxStyledTextCtrl(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxBORDER_SIMPLE),
      refresh_(this)
{
    SetName("Editor minimap");
    SetCodePage(wxSTC_CP_UTF8);
    SetReadOnly(true);
    SetUndoCollection(false);
    SetModEventMask(0);
    SetUseHorizontalScrollBar(false);
    SetUseVerticalScrollBar(false);
    SetWrapMode(wxSTC_WRAP_NONE);
    SetCaretWidth(0);
    for (int margin = 0; margin < 5; ++margin)
        SetMarginWidth(margin, 0);
    MarkerDefine(viewportMarker, wxSTC_MARK_BACKGROUND);
    Bind(wxEVT_TIMER, [this](wxTimerEvent&) { RefreshFromSource(); }, refresh_.GetId());
    Bind(wxEVT_STC_STYLENEEDED, [this](wxStyledTextEvent& event) {
        if (language_ == Language::Csv)
            StyleCsv(*this, event.GetPosition());
    });
    Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
        if (source_.get() && !refresh_.IsRunning())
            refresh_.StartOnce(viewportDelayMs);
        event.Skip();
    });
    Bind(wxEVT_LEFT_DOWN, &Minimap::OnClick, this);
    Bind(wxEVT_MOUSEWHEEL, &Minimap::OnWheel, this);
    ApplyAppearance(settings);
}

Minimap::~Minimap()
{
    if (auto* source = source_.get())
        source->Unbind(wxEVT_STC_UPDATEUI, &Minimap::OnSourceUpdate, this);
}

void Minimap::ApplyAppearance(const Settings& settings)
{
    font_ = settings.font;
    const double pointSize = settings.font.GetFractionalPointSize() * settings.minimapZoom / 100.0;
    font_.SetFractionalPointSize(std::max(1.0, pointSize));
    colors_ = settings.colors;
    const int opacity = std::clamp(settings.minimapOpacity, 15, 100);
    const auto background = colors_[backgroundIndex];
    for (std::size_t i = 0; i < colors_.size(); ++i) {
        if (i != backgroundIndex)
            colors_[i] = Blend(background, colors_[i], opacity);
    }
    MarkerSetBackground(viewportMarker,
        Blend(background, wxSystemSettings::GetColour(wxSYS_COLOUR_HIGHLIGHT), 23));
    ConfigureHighlighting(*this, language_, font_, colors_);
    markedFirst_ = markedLast_ = -1;
    RefreshFromSource();
}

void Minimap::SetSource(Editor* editor)
{
    if (source_.get() == editor && (editor || lastSourceLine_ < 0))
        return;
    refresh_.Stop();
    if (auto* source = source_.get())
        source->Unbind(wxEVT_STC_UPDATEUI, &Minimap::OnSourceUpdate, this);
    source_ = wxWeakRef<Editor>(editor);
    lastSourceLine_ = -1;
    wheelRemainder_ = 0;
    if (editor) {
        editor->Bind(wxEVT_STC_UPDATEUI, &Minimap::OnSourceUpdate, this);
        SetTabWidth(editor->GetTabWidth());
        RefreshFromSource();
    } else {
        SetReadOnly(false);
        ClearAll();
        SetReadOnly(true);
    }
}

void Minimap::OnSourceUpdate(wxStyledTextEvent& event)
{
    const auto* source = source_.get();
    if (source && (source->revision != revision_ || source->language != language_)) {
        if (source->revision != pendingRevision_ || !refresh_.IsRunning()) {
            pendingRevision_ = source->revision;
            refresh_.StartOnce(90);
        }
    } else if (!refresh_.IsRunning()
               && (event.GetUpdated() & (wxSTC_UPDATE_V_SCROLL | wxSTC_UPDATE_CONTENT))) {
        refresh_.StartOnce(viewportDelayMs);
    }
    event.Skip();
}

void Minimap::RefreshFromSource()
{
    auto* source = source_.get();
    if (!source)
        return;
    // The main editor can wrap. Minimap rows always correspond to document lines.
    const int firstSourceDisplayLine = source->GetFirstVisibleLine();
    const int sourceScreenLines = std::max(1, source->LinesOnScreen());
    const int lastLine = source->GetLineCount() - 1;
    const int first = std::clamp(source->DocLineFromVisible(firstSourceDisplayLine), 0, lastLine);
    const int last = std::clamp(
        source->DocLineFromVisible(firstSourceDisplayLine + sourceScreenLines - 1), first, lastLine);

    if (revision_ != source->revision || language_ != source->language
        || first < firstSourceLine_ || first > lastSourceLine_) {
        const auto slice = PreviewSlice(*source, first);
        const bool changeLexer = language_ != source->language;
        language_ = source->language;
        firstSourceLine_ = slice.firstLine;
        lastSourceLine_ = source->LineFromPosition(slice.end);
        if (slice.end < source->GetLength() && slice.end == source->PositionFromLine(lastSourceLine_))
            lastSourceLine_ = std::max(firstSourceLine_, lastSourceLine_ - 1);
        revision_ = pendingRevision_ = source->revision;
        const auto text = source->GetTextRangeRaw(slice.start, slice.end);
        SetReadOnly(false);
        SetTextRaw(text.data() ? text.data() : "");
        SetReadOnly(true);
        if (changeLexer)
            ConfigureHighlighting(*this, language_, font_, colors_);
        markedFirst_ = markedLast_ = -1;
    }
    const int localFirst = std::clamp(first - firstSourceLine_, 0, GetLineCount() - 1);
    const int localLast = std::clamp(last - firstSourceLine_, localFirst, GetLineCount() - 1);
    UpdateViewportMarkers(localFirst, localLast);
    const int screenLines = std::max(1, LinesOnScreen());
    const int desiredTop = localFirst + (localLast - localFirst - screenLines + 1) / 2;
    const int top = std::clamp(desiredTop, 0, std::max(0, GetLineCount() - screenLines));
    if (GetFirstVisibleLine() != top)
        SetFirstVisibleLine(top);
}

void Minimap::UpdateViewportMarkers(int first, int last)
{
    if (first == markedFirst_ && last == markedLast_)
        return;

    if (markedFirst_ < 0 || first > markedLast_ || last < markedFirst_) {
        MarkerDeleteAll(viewportMarker);
    } else {
        // Preserve overlapping lines so scrolling one row changes two markers.
        for (int line = markedFirst_; line < first; ++line)
            MarkerDelete(line, viewportMarker);
        for (int line = last + 1; line <= markedLast_; ++line)
            MarkerDelete(line, viewportMarker);
    }
    for (int line = first; line <= last; ++line) {
        if (line < markedFirst_ || line > markedLast_)
            MarkerAdd(line, viewportMarker);
    }
    markedFirst_ = first;
    markedLast_ = last;
}

void Minimap::OnClick(wxMouseEvent& event)
{
    if (auto* source = source_.get()) {
        if (source->revision != revision_)
            RefreshFromSource();
        const int position = PositionFromPoint(wxPoint(0, event.GetY()));
        if (position >= 0) {
            const int line = std::min(source->GetLineCount() - 1,
                                      firstSourceLine_ + LineFromPosition(position));
            const int firstDisplay = source->VisibleFromDocLine(line) - source->LinesOnScreen() / 2;
            source->SetFirstVisibleLine(std::max(0, firstDisplay));
            RefreshFromSource();
        }
    }
}

void Minimap::OnWheel(wxMouseEvent& event)
{
    auto* source = source_.get();
    const int delta = event.GetWheelDelta();
    if (!source || delta <= 0 || event.GetWheelAxis() != wxMOUSE_WHEEL_VERTICAL) {
        event.Skip();
        return;
    }
    wheelRemainder_ += event.GetWheelRotation();
    const int steps = wheelRemainder_ / delta;
    wheelRemainder_ %= delta;
    if (steps) {
        const int lines = event.IsPageScroll() ? source->LinesOnScreen() : event.GetLinesPerAction();
        source->LineScroll(0, -steps * std::max(1, lines));
        if (!refresh_.IsRunning() || refresh_.GetInterval() > viewportDelayMs)
            refresh_.StartOnce(viewportDelayMs);
    }
}

}  // namespace edlite
