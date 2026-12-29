// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "startup_error_win.h"
#include <zen/i18n.h>
#include <zen/process_exec.h>
#include <zen/scope_guard.h>
#include <zen/string_tools.h>
#include <zen/utf.h>
#include <zen/win.h>

using namespace zen;


bool fff::haveVisibleDesktop()
{
    USEROBJECTFLAGS flags = {};
    const HWINSTA station = ::GetProcessWindowStation(); //not owned
    return station && ::GetUserObjectInformationW(station, UOI_FLAGS, &flags, sizeof(flags), nullptr) && (flags.dwFlags & WSF_VISIBLE) != 0;
}


bool fff::showStartupError(const std::wstring& msg, const std::wstring& appName)
{
    if (writeToRedirectedStdErr(utfTo<std::string>(_("Error") + L": " + msg) + "\r\n"))
        return true;

    if (::AttachConsole(ATTACH_PARENT_PROCESS))
    {
        ZEN_ON_SCOPE_EXIT(::FreeConsole());
        const HANDLE hConsole = ::CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (hConsole == INVALID_HANDLE_VALUE)
            return false;
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hConsole));

        const std::wstring text = L"\r\n" + _("Error") + L": " + replaceCpy<std::wstring>(msg, L"\n", L"\r\n") + L"\r\n";
        DWORD charsWritten = 0;
        return ::WriteConsoleW(hConsole, text.c_str(), static_cast<DWORD>(text.size()), &charsWritten, nullptr) && haveVisibleDesktop();
    }

    if (!haveVisibleDesktop())
        return false;

    ::MessageBoxW(nullptr, msg.c_str(), (appName + L" - " + _("Error")).c_str(), MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return true;
}
