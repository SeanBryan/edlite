// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <string_view>

class wxString;
class wxWindow;

namespace edlite {

struct Settings;
struct TextDiff;

void ShowVisualDiff(wxWindow* parent, const Settings& settings,
                    const wxString& beforeLabel, const wxString& afterLabel,
                    std::string_view before, std::string_view after, const TextDiff& diff);

} // namespace edlite
