// SPDX-License-Identifier: GPL-3.0-only

#pragma once

class wxFrame;

namespace edlite {

enum class WindowAction { Minimize, Maximize, FullScreen };

void ConfigureWindowChrome(wxFrame& frame);
void ApplyWindowAction(wxFrame& frame, WindowAction action);

}  // namespace edlite
