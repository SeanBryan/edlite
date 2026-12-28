// SPDX-License-Identifier: GPL-3.0-only

#include "AppIcon.h"

#if wxUSE_LIBPNG && wxUSE_IMAGE && wxUSE_STREAMS
#include "AppIconData.h"

#include <wx/bitmap.h>
#include <wx/image.h>
#include <wx/imagpng.h>
#include <wx/mstream.h>
#endif

namespace edlite {

wxIcon LoadAppIcon()
{
    wxIcon icon;
#if wxUSE_LIBPNG && wxUSE_IMAGE && wxUSE_STREAMS
    // The native window uses the same artwork as the platform launcher.
    wxMemoryInputStream input(detail::appIconPng, sizeof(detail::appIconPng));
    wxPNGHandler handler;
    wxImage image;
    if (handler.LoadFile(&image, input, false) && image.IsOk()) {
        wxBitmap bitmap(image);
#ifdef __WXMSW__
        bitmap.UseAlpha();
#endif
        icon.CopyFromBitmap(bitmap);
    }
#endif
    return icon;
}

}  // namespace edlite
