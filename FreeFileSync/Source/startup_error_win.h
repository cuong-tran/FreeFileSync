// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#pragma once
#include <string>
#include <zen/zstring.h>


namespace fff
{
/*  Windows: an error before (or instead of) the first window of a GUI program. In this order
    - stderr, if the caller has redirected it into a file or pipe, e.g. RealTimeSync, which starts FreeFileSync through cmd.exe
    - the console that the program was started from
    - a message box, but only if somebody can see and close it: not in an invisible session, e.g. a service, or a scheduled task that runs
      "whether user is logged on or not": the process would hang forever
    returns false if nobody could be told: write a log file                                                                    */
bool showStartupError(const std::wstring& msg, const std::wstring& appName);

bool haveVisibleDesktop(); //can anybody see and close our windows?
}
