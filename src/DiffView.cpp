// SPDX-License-Identifier: GPL-3.0-only

#include "DiffView.h"

#include "Settings.h"
#include "TextDiff.h"

#include <algorithm>
#include <string>
#include <utility>
#include <vector>
#include <wx/button.h>
#include <wx/dialog.h>
#include <wx/event.h>
#include <wx/sizer.h>
#include <wx/stattext.h>
#include <wx/stc/stc.h>

namespace edlite {
namespace {

enum RowStyle { Context, Removed, Added, Modified, Padding };

struct MarginLine {
    int number;
    RowStyle style;
};

struct StyleRun {
    int start;
    int length;
    RowStyle style;
};

struct PaneText {
    std::string text;
    std::vector<MarginLine> lines;
    std::vector<StyleRun> runs;

    void Append(std::string_view content, int number, RowStyle style)
    {
        const int start = static_cast<int>(text.size());
        text.append(content);
        text += '\n';
        lines.push_back({number, style});
        if (style == Context)
            return;
        const int length = static_cast<int>(text.size()) - start;
        if (!runs.empty() && runs.back().style == style && runs.back().start + runs.back().length == start)
            runs.back().length += length;
        else
            runs.push_back({start, length, style});
    }
};

struct AlignedDiff {
    PaneText before;
    PaneText after;
    std::vector<int> changes;
};

AlignedDiff AlignRows(std::string_view before, std::string_view after, const TextDiff& diff)
{
    const auto oldLines = SplitDiffLines(before);
    const auto newLines = SplitDiffLines(after);
    AlignedDiff view;
    view.before.text.reserve(before.size());
    view.after.text.reserve(after.size());
    int oldLine = 0;
    int newLine = 0;
    const auto appendContext = [&](int end) {
        while (oldLine < end) {
            view.before.Append(oldLines[oldLine].text, oldLine + 1, Context);
            view.after.Append(newLines[newLine].text, newLine + 1, Context);
            ++oldLine;
            ++newLine;
        }
    };
    for (const auto& hunk : diff.hunks) {
        appendContext(hunk.beforeStart);
        view.changes.push_back(static_cast<int>(view.before.lines.size()));
        const int paired = std::min(hunk.beforeCount, hunk.afterCount);
        for (int i = 0; i < std::max(hunk.beforeCount, hunk.afterCount); ++i) {
            if (i < hunk.beforeCount) {
                view.before.Append(oldLines[oldLine].text, oldLine + 1, i < paired ? Modified : Removed);
                ++oldLine;
            } else {
                view.before.Append({}, 0, Padding);
            }
            if (i < hunk.afterCount) {
                view.after.Append(newLines[newLine].text, newLine + 1, i < paired ? Modified : Added);
                ++newLine;
            } else {
                view.after.Append({}, 0, Padding);
            }
        }
    }
    appendContext(static_cast<int>(oldLines.size()));
    return view;
}

wxColour Tint(const wxColour& background, const wxColour& color)
{
    const auto blend = [](int base, int accent) { return (4 * base + accent) / 5; };
    return wxColour(blend(background.Red(), color.Red()), blend(background.Green(), color.Green()),
                    blend(background.Blue(), color.Blue()));
}

class DiffPane : public wxStyledTextCtrl {
public:
    DiffPane(wxWindow* parent, const Settings& settings, PaneText pane)
        : wxStyledTextCtrl(parent, wxID_ANY), lines_(std::move(pane.lines))
    {
        const auto& foreground = settings.colors[static_cast<std::size_t>(ColorRole::Text)];
        const auto& background = settings.colors[static_cast<std::size_t>(ColorRole::Background)];
        StyleSetFont(wxSTC_STYLE_DEFAULT, settings.font);
        StyleSetForeground(wxSTC_STYLE_DEFAULT, foreground);
        StyleSetBackground(wxSTC_STYLE_DEFAULT, background);
        StyleClearAll();
        const wxColour colors[] = {background, wxColour(211, 54, 48), wxColour(46, 160, 70),
                                   wxColour(49, 130, 214), foreground};
        for (int style = Removed; style <= Padding; ++style) {
            StyleSetBackground(style, Tint(background, colors[style]));
            StyleSetEOLFilled(style, true);
        }
        StyleSetBackground(wxSTC_STYLE_LINENUMBER, Tint(background, foreground));
        SetMarginType(0, wxSTC_MARGIN_RTEXT);
        SetMarginWidth(0, TextWidth(wxSTC_STYLE_LINENUMBER, "+ 200000 "));
        SetMarginWidth(1, 0);
        SetMarginWidth(2, 0);
        SetWrapMode(wxSTC_WRAP_NONE);
        // Keep the same reachable rows on both sides even if scrollbars differ.
        SetEndAtLastLine(false);
        SetScrollWidth(1);
        SetScrollWidthTracking(true);
        SetUndoCollection(false);
        AddTextRaw(pane.text.data(), static_cast<int>(pane.text.size()));
        for (const auto& run : pane.runs) {
            StartStyling(run.start);
            SetStyling(run.length, run.style);
        }
        GotoPos(0);
        SetReadOnly(true);
        Bind(wxEVT_SIZE, [this](wxSizeEvent& event) {
            event.Skip();
            CallAfter([this] { ShowLineNumbers(); });
        });
    }

    void ShowLineNumbers()
    {
        const int first = GetFirstVisibleLine();
        const int last = std::min(first + LinesOnScreen() + 1, static_cast<int>(lines_.size()));
        if (first == firstNumber_ && last == lastNumber_)
            return;
        const int oldFirst = std::exchange(firstNumber_, first);
        const int oldLast = std::exchange(lastNumber_, last);
        for (int line = oldFirst; line < oldLast; ++line)
            if (line < first || line >= last)
                MarginSetText(line, {});
        for (int line = first; line < last; ++line) {
            if (line >= oldFirst && line < oldLast)
                continue;
            const auto& entry = lines_[line];
            if (entry.number == 0)
                continue;
            constexpr char signs[] = {' ', '-', '+', '~'};
            MarginSetText(line, wxString::Format("%c %d ", signs[entry.style], entry.number));
            MarginSetStyle(line, wxSTC_STYLE_LINENUMBER);
        }
    }

private:
    std::vector<MarginLine> lines_;
    int firstNumber_ = 0;
    int lastNumber_ = 0;
};

wxString Caption(wxString label, std::string_view text)
{
    if (!text.empty() && text.back() != '\n' && text.back() != '\r')
        label += " (no final newline)";
    return label;
}

} // namespace

void ShowVisualDiff(wxWindow* parent, const Settings& settings,
                    const wxString& beforeLabel, const wxString& afterLabel,
                    std::string_view before, std::string_view after, const TextDiff& diff)
{
    if (!diff.available)
        return;

    auto view = AlignRows(before, after, diff);
    int change = 0;
    wxDialog dialog(parent, wxID_ANY, "Visual Diff", wxDefaultPosition, wxDefaultSize,
                    wxDEFAULT_DIALOG_STYLE | wxRESIZE_BORDER);
    auto* layout = new wxBoxSizer(wxVERTICAL);
    auto* panes = new wxBoxSizer(wxHORIZONTAL);
    const auto addPane = [&](const wxString& caption, PaneText pane) {
        auto* column = new wxBoxSizer(wxVERTICAL);
        auto* header = new wxStaticText(&dialog, wxID_ANY, {}, wxDefaultPosition, wxDefaultSize,
                                        wxST_ELLIPSIZE_MIDDLE | wxST_NO_AUTORESIZE);
        header->SetLabelText(caption);
        header->SetToolTip(caption);
        column->Add(header, 0, wxEXPAND | wxBOTTOM, dialog.FromDIP(4));
        auto* editor = new DiffPane(&dialog, settings, std::move(pane));
        column->Add(editor, 1, wxEXPAND);
        panes->Add(column, 1, wxEXPAND | wxALL, dialog.FromDIP(4));
        return editor;
    };
    auto* left = addPane(Caption(beforeLabel, before), std::move(view.before));
    auto* right = addPane(Caption(afterLabel, after), std::move(view.after));
    layout->Add(panes, 1, wxEXPAND | wxALL, dialog.FromDIP(4));
    const auto linkScroll = [](DiffPane* source, DiffPane* other) {
        source->Bind(wxEVT_STC_UPDATEUI, [source, other](wxStyledTextEvent& event) {
            if (event.GetUpdated() & wxSTC_UPDATE_V_SCROLL) {
                const int first = source->GetFirstVisibleLine();
                if (first != other->GetFirstVisibleLine())
                    other->SetFirstVisibleLine(first);
            }
            source->ShowLineNumbers();
        });
    };
    linkScroll(left, right);
    linkScroll(right, left);

    auto* actions = new wxBoxSizer(wxHORIZONTAL);
    auto* status = new wxStaticText(&dialog, wxID_ANY, "No differences.");
    auto* previous = new wxButton(&dialog, wxID_ANY, "&Previous Change");
    auto* next = new wxButton(&dialog, wxID_ANY, "&Next Change");
    auto* close = new wxButton(&dialog, wxID_CLOSE, "Close");
    actions->Add(status, 1, wxALIGN_CENTER_VERTICAL | wxRIGHT, dialog.FromDIP(8));
    for (auto* button : {previous, next, close})
        actions->Add(button, 0, wxLEFT, dialog.FromDIP(6));
    layout->Add(actions, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, dialog.FromDIP(8));

    const int count = static_cast<int>(view.changes.size());
    const auto showChange = [&] {
        previous->Enable(change > 0);
        next->Enable(change + 1 < count);
        if (count == 0)
            return;
        const int first = std::max(0, view.changes[change] - 2);
        left->SetFirstVisibleLine(first);
        right->SetFirstVisibleLine(first);
        left->ShowLineNumbers();
        right->ShowLineNumbers();
        auto label = wxString::Format("Change %d of %d", change + 1, count);
        if (diff.limited)
            label += " (large changes grouped)";
        status->SetLabel(label);
    };
    previous->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { --change; showChange(); });
    next->Bind(wxEVT_BUTTON, [&](wxCommandEvent&) { ++change; showChange(); });
    close->Bind(wxEVT_BUTTON, [&dialog](wxCommandEvent&) { dialog.EndModal(wxID_CLOSE); });
    dialog.SetEscapeId(wxID_CLOSE);
    dialog.SetSizer(layout);
    dialog.SetMinClientSize(dialog.FromDIP(wxSize(640, 350)));
    dialog.SetClientSize(dialog.FromDIP(wxSize(900, 565)));
    dialog.CentreOnParent();
    dialog.Layout();
    left->ShowLineNumbers();
    right->ShowLineNumbers();
    showChange();
    left->SetFocus();
    dialog.ShowModal();
}

} // namespace edlite
