// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <atomic>
#include <chrono>
#include <future>
#include <optional>
#include <utility>
#include <wx/progdlg.h>

namespace edlite {

// Keep file I/O and comparison work off the GUI thread. The worker sees only
// plain inputs and a cancellation flag, while the caller owns the dialog.
template <typename Work>
auto RunBackgroundTask(wxWindow* parent, const wxString& title, const wxString& message, Work work)
    -> std::optional<decltype(work(std::declval<const std::atomic<bool>&>()))>
{
    std::atomic<bool> cancel{false};
    auto result = std::async(std::launch::async, [&] { return work(cancel); });
    constexpr auto interval = std::chrono::milliseconds(25);
    if (result.wait_for(interval) != std::future_status::ready) {
        wxProgressDialog progress(title, message, 100, parent, wxPD_APP_MODAL | wxPD_CAN_ABORT | wxPD_AUTO_HIDE);
        while (result.wait_for(interval) != std::future_status::ready) {
            if (!cancel && !progress.Pulse(message))
                cancel = true;
        }
        progress.Hide();
    }
    if (cancel)
        return std::nullopt;
    return result.get();
}

}  // namespace edlite
