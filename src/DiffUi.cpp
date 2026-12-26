// SPDX-License-Identifier: GPL-3.0-only

#include "MainFrame.h"

#include "BackgroundTask.h"
#include "DiffView.h"
#include "GitChanges.h"
#include "TextDiff.h"

#include <exception>
#include <string>
#include <utility>
#include <wx/filedlg.h>
#include <wx/filename.h>
#include <wx/msgdlg.h>
#include <wx/weakref.h>

namespace edlite {
namespace {

struct Comparison {
    std::string baseline;
    TextDiff diff;
    wxString error;
};

}  // namespace

void MainFrame::CompareActiveFile(DiffBase base)
{
    const wxWeakRef<MainFrame> frame(this);
    const wxWeakRef<FileEditor> target(ActiveEditor());
    if (!target.get())
        return;

    wxString sourcePath = target->path;
    if (base == DiffBase::File) {
        const auto directory = sourcePath.empty() ? folder_ : wxFileName(sourcePath).GetPath();
        wxFileDialog chooser(this, "Choose a File to Compare", directory, {}, wxFileSelectorDefaultWildcardStr,
                             wxFD_OPEN | wxFD_FILE_MUST_EXIST);
        if (chooser.ShowModal() != wxID_OK || !frame.get() || closing_ || target.get() != ActiveEditor())
            return;
        sourcePath = chooser.GetPath();
    }
    if (!target.get() || sourcePath.empty())
        return;

    const auto length = static_cast<std::size_t>(target->GetLength());
    if (length > diffByteLimit) {
        wxMessageBox("Visual Diff supports text up to 2 MiB per side.", "Visual Diff", wxOK | wxICON_INFORMATION, this);
        return;
    }
    const auto bytes = target->GetTextRaw();
    if (!bytes.data() && length != 0)
        return;
    const std::string buffer(bytes.data() ? bytes.data() : "", length);
    if (buffer.find('\0') != std::string::npos) {
        wxMessageBox("Visual Diff requires a text buffer.", "Visual Diff", wxOK | wxICON_INFORMATION, this);
        return;
    }
    const auto root = base == DiffBase::GitIndex ? GitProjectFor(sourcePath) : wxString();
    const auto encoding = base == DiffBase::Saved ? std::make_optional(target->encoding) : std::nullopt;
    const wxString currentPath = target->path.empty() ? wxString("Untitled") : target->path;
    wxString afterLabel = "Buffer — " + currentPath;
    if (target->GetModify() || target->recovered)
        afterLabel += " (unsaved)";
    const wxString beforeLabel = base == DiffBase::GitIndex ? "Git index — " + sourcePath
        : base == DiffBase::Saved ? "Saved — " + sourcePath : sourcePath;

    std::optional<Comparison> comparison;
    try {
        comparison = RunBackgroundTask(this, "Visual Diff", "Comparing text…", [&](const auto& cancel) {
            Comparison result;
            if (base == DiffBase::GitIndex) {
                if (!ReadGitBaseline(root, sourcePath, result.baseline, result.error, cancel)) {
                    if (result.error.empty() && !cancel)
                        result.error = "No local Git baseline is available for this file. Open its repository root "
                                       "to compare tracked or unignored files.";
                    return result;
                }
            } else {
                TextFile file;
                // UTF-16 can use two disk bytes for each decoded ASCII byte.
                constexpr auto diskLimit = 2 * diffByteLimit + 4;
                if (!ReadTextFile(sourcePath, file, result.error, encoding, diskLimit))
                    return result;
                result.baseline = std::move(file.utf8);
            }
            result.diff = CompareText(result.baseline, buffer, cancel);
            if (!result.diff.available && !cancel)
                result.error = "Visual Diff supports text up to 2 MiB and 200,000 lines per side.";
            return result;
        });
    } catch (const std::exception&) {
        if (frame.get() && !closing_)
            ShowApplicationStatus("Could not complete the visual diff.");
        return;
    }
    if (!frame.get() || closing_ || !comparison)
        return;
    if (!comparison->error.empty()) {
        wxMessageBox(comparison->error, "Visual Diff", wxOK | wxICON_INFORMATION, this);
        return;
    }
    if (comparison->diff.available)
        ShowVisualDiff(this, settings_, beforeLabel, afterLabel, comparison->baseline, buffer, comparison->diff);
}

}  // namespace edlite
