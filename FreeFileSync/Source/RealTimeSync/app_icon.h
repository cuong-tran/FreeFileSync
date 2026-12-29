// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <zen/build_info.h>
#include <wx/icon.h>
#include <wx+/image_resources.h>

namespace rts
{
inline
wxIconBundle getRtsIcon() //see FFS/app_icon.h
{
#if defined ZEN_WIN //all sizes of the program's icon (win/app.rc): wxWidgets picks one each for the title bar and for the taskbar and Alt+Tab
    return wxIconBundle(L"AAAA_APP_ICON", nullptr /*module: this program*/);
#else
    using namespace zen;
    assert(loadImage("RealTimeSync").GetWidth () == loadImage("RealTimeSync").GetHeight() &&
           loadImage("RealTimeSync").GetWidth() == dipToScreen(128));
    wxIcon icon;
    icon.CopyFromBitmap(loadImage("RealTimeSync", dipToScreen(64)));
    return icon;
#endif

}
}
