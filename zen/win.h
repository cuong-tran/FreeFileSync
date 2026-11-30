// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include "build_info.h"

#ifndef ZEN_WIN
    #error "zen/win.h is for Windows builds only"
#endif

//<windows.h> for zen's Windows code: include this instead of <windows.h>. The target macros come from the compiler flags
//(winTargetFlags in FreeFileSync/Source/platform.mk), because any C++ library header may include the mingw-w64 headers first,
//which would then settle on their defaults (Windows 7, ANSI functions, min/max macros).
#if !defined _WIN32_WINNT || _WIN32_WINNT < 0x0A00
    #error "build with -D_WIN32_WINNT=0x0A00 (winTargetFlags in FreeFileSync/Source/platform.mk): Windows 10 is the oldest version supported"
#endif
#if !defined UNICODE || !defined _UNICODE
    #error "build with -DUNICODE -D_UNICODE (winTargetFlags in FreeFileSync/Source/platform.mk)"
#endif
#ifndef NOMINMAX
    #error "build with -DNOMINMAX (winTargetFlags in FreeFileSync/Source/platform.mk): windows.h's min/max macros break std::min/std::max"
#endif

#ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN //files that need more (shellapi.h, winsock2.h, ...) include it themselves
#endif
#include <windows.h>
