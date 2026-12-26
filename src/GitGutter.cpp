// SPDX-License-Identifier: GPL-3.0-only

#include "GitGutter.h"

#include "Completion.h"
#include "TextDiff.h"

#include <algorithm>
#include <exception>
#include <string>
#include <utility>
#include <wx/wupdlock.h>

namespace edlite {
namespace {

constexpr int gutterMargin = 3;
constexpr int firstMarker = 12;
constexpr int markerCount = 3;
constexpr std::size_t paintBatch = 4096;

void ResetMargin(Editor& editor, bool available = false)
{
    const wxWindowUpdateLocker lock(&editor);
    for (int i = 0; i < markerCount; ++i)
        editor.MarkerDeleteAll(firstMarker + i);
    const int width = available ? editor.FromDIP(5) : 0;
    if (editor.GetMarginWidth(gutterMargin) != width)
        editor.SetMarginWidth(gutterMargin, width);
}

void ConfigureMargin(Editor& editor)
{
    const wxColour colors[] = {wxColour(40, 148, 73), wxColour(31, 111, 200), wxColour(209, 52, 47)};
    for (int i = 0; i < markerCount; ++i)
        editor.MarkerDefine(firstMarker + i, wxSTC_MARK_FULLRECT, colors[i], colors[i]);
    editor.SetMarginType(gutterMargin, wxSTC_MARGIN_SYMBOL);
    editor.SetMarginMask(gutterMargin, ((1 << markerCount) - 1) << firstMarker);
}

}  // namespace

GitGutter::GitGutter()
{
    Bind(wxEVT_TIMER, &GitGutter::Update, this, timer_.GetId());
}

GitGutter::~GitGutter()
{
    Stop();
}

void GitGutter::Show(Editor* editor, const wxString& project)
{
    const auto path = editor ? editor->path : wxString();
    if (editor_.get() == editor && project_ == project && path_ == path)
        return;
    if (auto* previous = editor_.get())
        ResetMargin(*previous);
    editor_ = wxWeakRef<Editor>(editor);
    project_ = project;
    path_ = path;
    status_.clear();
    if (editor)
        ConfigureMargin(*editor);
    Refresh();
}

void GitGutter::Changed(const Editor& editor)
{
    if (editor_.get() == &editor)
        Refresh();
}

void GitGutter::Refresh()
{
    pending_.clear();
    nextMark_ = 0;
    if (cancel_)
        cancel_->store(true);
    due_ = Clock::time_point::max();
    if (editor_.get() && !project_.empty() && !path_.empty())
        due_ = Clock::now() + std::chrono::milliseconds(180);
    if (job_.valid() || due_ != Clock::time_point::max()) {
        if (!timer_.IsRunning())
            timer_.Start(45);
    } else {
        timer_.Stop();
    }
}

void GitGutter::Stop()
{
    timer_.Stop();
    if (cancel_)
        cancel_->store(true);
    editor_ = wxWeakRef<Editor>();
}

void GitGutter::Update(wxTimerEvent&)
{
    if (job_.valid()) {
        if (job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
            return;
        GitChanges changes;
        try {
            changes = job_.get();
        } catch (const std::exception&) {
            changes.status = "Git line indicators are unavailable.";
        }
        if (auto* editor = editor_.get(); editor && !cancel_->load()) {
            ResetMargin(*editor, changes.available);
            pending_ = std::move(changes.lines);
            nextMark_ = 0;
            status_ = changes.status;
        }
        cancel_.reset();
    }
    PaintPending();
    if (due_ == Clock::time_point::max()) {
        if (pending_.empty())
            timer_.Stop();
        return;
    }
    if (Clock::now() < due_)
        return;
    due_ = Clock::time_point::max();
    auto* editor = editor_.get();
    if (!editor)
        return;
    const int length = editor->GetLength();
    if (static_cast<std::size_t>(length) > diffByteLimit) {
        ResetMargin(*editor);
        status_ = "Git line indicators are limited to 2 MiB buffers.";
        return;
    }
    const auto bytes = editor->GetTextRaw();
    if (!bytes.data() && length != 0)
        return;
    cancel_ = std::make_shared<std::atomic<bool>>(false);
    try {
        job_ = std::async(std::launch::async, [project = project_, path = path_, cancel = cancel_,
                text = std::string(bytes.data() ? bytes.data() : "", length)] {
            return FindGitChanges(project, path, text, *cancel);
        });
    } catch (const std::exception&) {
        cancel_.reset();
        ResetMargin(*editor);
        status_ = "Could not start Git line analysis.";
    }
}

void GitGutter::PaintPending()
{
    auto* editor = editor_.get();
    if (!editor) {
        pending_.clear();
        return;
    }
    if (pending_.empty())
        return;
    const wxWindowUpdateLocker lock(editor);
    const int lastLine = editor->GetLineCount() - 1;
    const auto end = std::min(pending_.size(), nextMark_ + paintBatch);
    for (; nextMark_ < end; ++nextMark_) {
        const auto& change = pending_[nextMark_];
        editor->MarkerAdd(std::clamp(change.line, 0, lastLine), firstMarker + static_cast<int>(change.kind));
    }
    if (nextMark_ == pending_.size())
        pending_.clear();
}

}  // namespace edlite
