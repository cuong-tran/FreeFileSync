// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "resolve_path_win.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <memory>
#include <mutex>
#include <thread>
#include "file_path.h"
#include "i18n.h"
#include "scope_guard.h"
#include "string_tools.h"
#include "utf.h"
#include "win.h"
#include <objbase.h>      //CoTaskMemFree
#include <shlobj.h>       //SHGetKnownFolderPath
#include <knownfolders.h>

using namespace zen;


namespace
{
struct SpecialFolder
{
    const char* macroName;
    const KNOWNFOLDERID& folderId;
    const char* oldName = nullptr; //FreeFileSync 7.6; still valid
};
const SpecialFolder specialFolders[]
{
    {"csidl_Desktop",         FOLDERID_Desktop},          //C:\Users\<user>\Desktop
    {"csidl_PublicDesktop",   FOLDERID_PublicDesktop},    //C:\Users\Public\Desktop
    {"csidl_Favorites",       FOLDERID_Favorites},
    {"csidl_Documents",       FOLDERID_Documents, "csidl_MyDocuments"},
    {"csidl_PublicDocuments", FOLDERID_PublicDocuments},
    {"csidl_Music",           FOLDERID_Music,     "csidl_MyMusic"},
    {"csidl_PublicMusic",     FOLDERID_PublicMusic},
    {"csidl_Pictures",        FOLDERID_Pictures,  "csidl_MyPictures"},
    {"csidl_PublicPictures",  FOLDERID_PublicPictures},
    {"csidl_Videos",          FOLDERID_Videos,    "csidl_MyVideos"},
    {"csidl_PublicVideos",    FOLDERID_PublicVideos},
    {"csidl_Downloads",       FOLDERID_Downloads},
    {"csidl_PublicDownloads", FOLDERID_PublicDownloads},
    {"csidl_Nethood",         FOLDERID_NetHood},          //C:\Users\<user>\AppData\Roaming\Microsoft\Windows\Network Shortcuts
    {"csidl_StartMenu",       FOLDERID_StartMenu},        //C:\Users\<user>\AppData\Roaming\Microsoft\Windows\Start Menu
    {"csidl_PublicStartMenu", FOLDERID_CommonStartMenu},  //C:\ProgramData\Microsoft\Windows\Start Menu
    {"csidl_Programs",        FOLDERID_Programs},         //...\Start Menu\Programs
    {"csidl_PublicPrograms",  FOLDERID_CommonPrograms},
    {"csidl_Startup",         FOLDERID_Startup},          //...\Start Menu\Programs\Startup
    {"csidl_PublicStartup",   FOLDERID_CommonStartup},
    {"csidl_Templates",       FOLDERID_Templates},
    {"csidl_PublicTemplates", FOLDERID_CommonTemplates},
    {"csidl_Resources",       FOLDERID_ResourceDir},      //C:\Windows\Resources
    {"csidl_QuickLaunch",     FOLDERID_QuickLaunch},
};


Zstring getFolderPath(const KNOWNFOLDERID& folderId) //empty on error
{
    PWSTR path = nullptr;
    const HRESULT hr = ::SHGetKnownFolderPath(folderId, KF_FLAG_DONT_VERIFY, nullptr /*hToken*/, &path);
    ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(path)); //"whether SHGetKnownFolderPath succeeds or not"
    return SUCCEEDED(hr) && path ? utfTo<Zstring>(path) : Zstring();
}


bool isLocalDrive(const std::wstring& rootPath) //"E:\"; doesn't access the drive
{
    if (const UINT type = ::GetDriveTypeW(rootPath.c_str());
        type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
        return false;

    //"subst X: C:\folder": has the name of the volume of C:, but is no second volume
    wchar_t target[MAX_PATH] = {};
    return ::QueryDosDeviceW(rootPath.substr(0, 2).c_str(), target, MAX_PATH) != 0 && !startsWith(std::wstring(target), L"\\??\\");
}


std::wstring readVolumeName(const std::wstring& rootPath) //empty on error; may block
{
    ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); //card readers: no "there is no disk in the drive"

    wchar_t volumeName[MAX_PATH + 1] = {};
    return ::GetVolumeInformationW(rootPath.c_str(), volumeName, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0) ? volumeName : L"";
}


struct Volume
{
    Zstring rootPath;
    Zstring name;
};
std::vector<Volume> getLocalVolumes()
{
    constexpr std::chrono::seconds TIME_LIMIT(10); //a sleeping hard disk needs some seconds

    struct Result
    {
        std::mutex lock;
        std::condition_variable changed;
        size_t pending = 0;
        std::vector<Volume> volumes;
    };
    auto result = std::make_shared<Result>(); //outlives a thread that hangs

    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if (const std::wstring rootPath = {static_cast<wchar_t>(L'A' + i), L':', L'\\'};
            (drives & (1u << i)) != 0 && isLocalDrive(rootPath))
        {
            {
                std::lock_guard dummy(result->lock);
                ++result->pending;
            }
            std::thread([rootPath, result]
            {
                Volume volume{utfTo<Zstring>(rootPath), utfTo<Zstring>(readVolumeName(rootPath))};

                std::lock_guard dummy(result->lock);
                result->volumes.push_back(std::move(volume));
                --result->pending;
                result->changed.notify_all();
            }).detach();
        }

    std::unique_lock dummy(result->lock);
    result->changed.wait_for(dummy, TIME_LIMIT, [&] { return result->pending == 0; });

    std::vector<Volume> output = result->volumes;
    std::sort(output.begin(), output.end(), [](const Volume& lhs, const Volume& rhs) { return lhs.rootPath < rhs.rootPath; });
    return output;
}


Zstring getNameInBrackets(const Zstring& pathPhrase) //"[name]\folder" => "name"
{
    if (!startsWith(pathPhrase, Zstr('[')))
        return {};
    return beforeFirst(Zstring(pathPhrase.begin() + 1, pathPhrase.end()), Zstr(']'), IfNotFoundReturn::none);
}
}


std::optional<Zstring> zen::getSpecialFolder(ZstringView macroName)
{
    for (const SpecialFolder& folder : specialFolders)
        if (equalAsciiNoCase(macroName, folder.macroName) || (folder.oldName && equalAsciiNoCase(macroName, folder.oldName)))
            if (const Zstring folderPath = getFolderPath(folder.folderId);
                !folderPath.empty())
                return folderPath;
    return std::nullopt;
}


std::vector<std::pair<Zstring, Zstring>> zen::getSpecialFolders()
{
    std::vector<std::pair<Zstring, Zstring>> output;
    for (const SpecialFolder& folder : specialFolders)
        if (const Zstring folderPath = getFolderPath(folder.folderId);
            !folderPath.empty())
            output.emplace_back(folder.macroName, folderPath);
    return output;
}


std::vector<Zstring> zen::getVolumesByName(const Zstring& volumeName)
{
    std::vector<Zstring> output;
    if (!volumeName.empty())
        for (const Volume& volume : getLocalVolumes())
            if (equalNativePath(volume.name, volumeName))
                output.push_back(volume.rootPath);
    return output;
}


Zstring zen::getVolumeName(const Zstring& rootPath)
{
    const std::vector<Volume> volumes = getLocalVolumes();
    for (const Volume& volume : volumes)
        if (equalNativePath(volume.rootPath, rootPath) &&
            !contains(volume.name, Zstr(']'))) //couldn't be found again
            if (std::count_if(volumes.begin(), volumes.end(), [&](const Volume& v) { return equalNativePath(v.name, volume.name); }) == 1)
                return volume.name;
    return {};
}


std::wstring zen::getUnresolvedPathError(const Zstring& pathPhrase)
{
    const std::wstring name = utfTo<std::wstring>(getNameInBrackets(pathPhrase));
    if (name.empty())
        return startsWith(pathPhrase, Zstr('%')) ?
               L"The special folder macro is not known: " + utfTo<std::wstring>(pathPhrase) :
               L"The volume name is missing: " + utfTo<std::wstring>(pathPhrase);

    std::wstring drives;
    for (const Zstring& rootPath : getVolumesByName(utfTo<Zstring>(name)))
        drives += (drives.empty() ? L"" : L", ") + utfTo<std::wstring>(rootPath);

    if (contains(drives, L','))
        return L"Several volumes have the name \"" + name + L"\": " + drives + L"\nRename one of them, or use the drive letter.";
    if (!drives.empty())
        return L"The volume \"" + name + L"\" was not available before, but is now: " + drives + L"\nPlease try again.";
    return L"There is no local drive with the volume name \"" + name + L"\".";
}
