// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of zen/sys_info.h (Linux and macOS: sys_info.cpp)
#include "sys_info.h"
#include "file_access.h"
#include "sys_version.h"
#include "build_info.h"

#if defined ZEN_WIN
#include "win.h"
#include <shlobj.h> //SHGetKnownFolderPath

using namespace zen;


namespace
{
Zstring getKnownFolderPath(REFKNOWNFOLDERID folderId, const char* folderName) //throw FileError
{
    //the folder as the user set it (e.g. Downloads moved to another drive), not an environment variable; KF_FLAG_DONT_VERIFY:
    //the path even if the folder doesn't exist (yet)
    PWSTR path = nullptr;
    const HRESULT hr = ::SHGetKnownFolderPath(folderId, KF_FLAG_DONT_VERIFY, nullptr /*hToken: the current user*/, &path);
    ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(path)); //"must be freed [...] whether SHGetKnownFolderPath succeeds or not"
    if (FAILED(hr) || !path)
        throw FileError(_("Cannot get process information."), formatHResult(std::string("SHGetKnownFolderPath(") + folderName + ')', hr));
    return fromWinApiPath(path);
}
}


Zstring zen::getLoginUser() //throw FileError
{
    //the user this process runs as; an elevated process (the counterpart of root) still runs as the user who started it
    std::wstring buf(256 + 1 /*UNLEN + 1*/, L'\0');
    DWORD bufSize = static_cast<DWORD>(buf.size());
    if (!::GetUserNameW(buf.data(), &bufSize))
        THROW_LAST_FILE_ERROR(_("Cannot get process information."), "GetUserName");
    buf.resize(bufSize > 0 ? bufSize - 1 : 0); //bufSize includes the terminating null
    return utfTo<Zstring>(buf);
}


Zstring zen::getHostName() //throw FileError
{
    //the DNS host name without domain, like gethostname() on Linux; unlike the NetBIOS name not truncated to 15 characters
    DWORD bufSize = 0;
    ::GetComputerNameExW(ComputerNameDnsHostname, nullptr, &bufSize); //ERROR_MORE_DATA, bufSize includes the terminating null
    std::wstring buf(std::max<DWORD>(bufSize, 1), L'\0');
    bufSize = static_cast<DWORD>(buf.size());
    if (!::GetComputerNameExW(ComputerNameDnsHostname, buf.data(), &bufSize))
        THROW_LAST_FILE_ERROR(_("Cannot get process information."), "GetComputerNameEx(ComputerNameDnsHostname)");
    buf.resize(bufSize); //without the terminating null on success
    return utfTo<Zstring>(buf);
}


ComputerModel zen::getComputerModel() //throw FileError
{
    //best effort: what the firmware reports (SMBIOS), as Windows copied it into the registry; empty if missing (VMs, Wine)
    auto readBiosValue = [](const wchar_t* valueName) -> std::wstring
    {
        std::wstring buf(256, L'\0');
        DWORD bufBytes = static_cast<DWORD>(buf.size() * sizeof(wchar_t));
        if (::RegGetValueW(HKEY_LOCAL_MACHINE, LR"(HARDWARE\DESCRIPTION\System\BIOS)", valueName, RRF_RT_REG_SZ, nullptr, buf.data(), &bufBytes) != ERROR_SUCCESS)
            return {};
        buf.resize(bufBytes / sizeof(wchar_t));
        while (!buf.empty() && buf.back() == L'\0')
            buf.pop_back();
        return trimCpy(buf);
    };

    ComputerModel cm;
    cm.model  = readBiosValue(L"SystemProductName");
    cm.vendor = readBiosValue(L"SystemManufacturer");

    //clean up what firmware puts there when the manufacturer left it empty (same as on Linux)
    for (std::wstring* value : {&cm.model, &cm.vendor})
        for (const wchar_t* dummyModel :
             {
                 L"To Be Filled By O.E.M.", L"Default string", L"$(DEFAULT_STRING)", L"Undefined", L"empty", L"O.E.M", L"OEM", L"NA",
                 L"System Product Name", L"Please change product name", L"INVALID", L"System manufacturer", L"System Manufacturer"
             })
            if (equalAsciiNoCase(*value, dummyModel))
            {
                value->clear();
                break;
            }
    return cm;
}


std::wstring zen::getOsDescription()
{
    const OsVersionDetail verDetail = getOsVersion();
    return verDetail.osName + L" (" + verDetail.osVersionRaw + L')'; //e.g. "Windows 11 (10.0.26100)"
}


Zstring zen::getProcessPath() //throw FileError
{
    //GetModuleFileNameW() truncates silently, returning the buffer size: grow until it fits (paths can be longer than MAX_PATH)
    std::wstring buf(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD charsWritten = ::GetModuleFileNameW(nullptr /*the .exe*/, buf.data(), static_cast<DWORD>(buf.size()));
        if (charsWritten == 0)
            THROW_LAST_FILE_ERROR(_("Cannot get process information."), "GetModuleFileName");
        if (charsWritten < buf.size())
            return fromWinApiPath(std::wstring_view(buf.data(), charsWritten));
        buf.resize(buf.size() * 2);
    }
}


Zstring zen::getUserHome() //throw FileError
{
    return getKnownFolderPath(FOLDERID_Profile, "FOLDERID_Profile"); //C:\Users\<name>
}


Zstring zen::getUserDataPath() //throw FileError
{
    return getKnownFolderPath(FOLDERID_RoamingAppData, "FOLDERID_RoamingAppData"); //%APPDATA%: C:\Users\<name>\AppData\Roaming
}


Zstring zen::getUserDownloadsPath() //throw FileError
{
    return getKnownFolderPath(FOLDERID_Downloads, "FOLDERID_Downloads");
}


bool zen::runningElevated() //throw FileError
{
    //"elevated": an administrator's full token (UAC), the counterpart of root; a standard user or a filtered admin token isn't
    HANDLE hToken = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &hToken))
        THROW_LAST_FILE_ERROR(_("Cannot get process information."), "OpenProcessToken");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hToken));

    TOKEN_ELEVATION elevation = {};
    DWORD bytesReturned = 0;
    if (!::GetTokenInformation(hToken, TokenElevation, &elevation, sizeof(elevation), &bytesReturned))
        THROW_LAST_FILE_ERROR(_("Cannot get process information."), "GetTokenInformation(TokenElevation)");
    return elevation.TokenIsElevated != 0;
}
#endif
