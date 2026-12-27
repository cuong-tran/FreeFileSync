// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "resolve_path_win.h"
#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <thread>
#include "file_path.h"
#include "i18n.h"
#include "scope_guard.h"
#include "string_tools.h"
#include "sys_error.h"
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


std::vector<impl::LocalDrive> getLocalDrives() //doesn't access the drives
{
    std::vector<impl::LocalDrive> output;
    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if ((drives & (1u << i)) != 0)
        {
            const std::wstring rootPath = {static_cast<wchar_t>(L'A' + i), L':', L'\\'};

            if (const UINT type = ::GetDriveTypeW(rootPath.c_str());
                type != DRIVE_FIXED && type != DRIVE_REMOVABLE && type != DRIVE_RAMDISK)
                continue;

            //"subst X: C:\folder": has the name of the volume of C:, but is no second volume
            wchar_t device[MAX_PATH] = {};
            if (::QueryDosDeviceW(rootPath.substr(0, 2).c_str(), device, MAX_PATH) != 0 && !startsWith(std::wstring(device), L"\\??\\"))
                output.push_back({rootPath, device});
        }
    return output;
}


uint32_t readVolumeName(const std::wstring& rootPath, std::wstring& volumeName) //returns error code; may block
{
    ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); //card readers: no "there is no disk in the drive"

    wchar_t buf[MAX_PATH + 1] = {};
    if (!::GetVolumeInformationW(rootPath.c_str(), buf, MAX_PATH + 1, nullptr, nullptr, nullptr, nullptr, 0))
        return ::GetLastError();
    volumeName = buf;
    return ERROR_SUCCESS;
}


bool isWithoutVolume(uint32_t ec) //e.g. an empty card reader. All other errors: there may be a volume, with any name
{
    return ec == ERROR_NOT_READY || ec == ERROR_NO_MEDIA_IN_DRIVE;
}


/*  A thread per drive, because the answer of a drive may take long, or never come: a sleeping hard disk needs some seconds, a broken one hangs
    - one question per drive at a time: whoever asks while a drive hangs waits for the same answer, and only until the time limit of the first one,
      so that a hanging drive blocks once, not each time a path is resolved (GUI: for each key; RealTimeSync: each second)
    - no cache: an answer is used by those who have waited for it, and then forgotten. The drive letter may belong to another volume a moment later */
struct VolumeQuery
{
    std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    std::chrono::milliseconds timeLimit{};
    bool done = false;
    uint32_t ec = ERROR_SUCCESS;
    std::wstring volumeName;
};
struct VolumeQueries
{
    std::mutex lock;
    std::condition_variable answered;
    std::map<impl::LocalDrive, std::shared_ptr<VolumeQuery>> running;
    std::set<impl::LocalDrive> slowDrives; //the last answer came too late, and was an error: don't wait as long again
    impl::VolumeApi api{getLocalDrives, readVolumeName, std::chrono::seconds(10)};
};
VolumeQueries& getVolumeQueries()
{
    static VolumeQueries& queries = *new VolumeQueries; //never destroyed: a drive may answer while the process ends
    return queries;
}


struct Volume
{
    impl::LocalDrive drive;
    bool answered = false; //in time
    uint32_t ec = ERROR_SUCCESS;
    std::wstring name;
};
std::vector<Volume> getVolumes(const std::vector<impl::LocalDrive>& drives, std::chrono::milliseconds timeLimit)
{
    VolumeQueries& all = getVolumeQueries();
    std::unique_lock dummy(all.lock);

    std::vector<std::pair<impl::LocalDrive, std::shared_ptr<VolumeQuery>>> queries;
    for (const impl::LocalDrive& drive : drives)
    {
        auto it = all.running.find(drive);
        if (it == all.running.end())
        {
            auto query = std::make_shared<VolumeQuery>();
            query->timeLimit = all.slowDrives.contains(drive) ? all.api.timeLimit / 10 : all.api.timeLimit;

            std::thread([drive, query, limit = all.api.timeLimit, readName = all.api.readVolumeName, &all]
            {
                std::wstring volumeName;
                const uint32_t ec = readName(drive.rootPath, volumeName);

                std::lock_guard dummy2(all.lock);
                query->done = true;
                query->ec = ec;
                query->volumeName = std::move(volumeName);
                all.running.erase(drive);

                if (ec == ERROR_SUCCESS || isWithoutVolume(ec))
                    all.slowDrives.erase(drive);
                else if (std::chrono::steady_clock::now() > query->startTime + limit)
                    all.slowDrives.insert(drive);
                all.answered.notify_all();
            }).detach(); //the thread waits for "all.lock" before it needs the entry in "running"
            it = all.running.emplace(drive, query).first;
        }
        queries.emplace_back(drive, it->second);
    }

    std::vector<Volume> output;
    for (const auto& [drive, query] : queries)
    {
        all.answered.wait_until(dummy, query->startTime + std::min(query->timeLimit, timeLimit), [&q = *query] { return q.done; });
        output.push_back({drive, query->done, query->ec, query->volumeName});
    }
    return output;
}


impl::VolumeApi getVolumeApi()
{
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    return all.api;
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


impl::VolumeApi zen::impl::setVolumeApi(const VolumeApi& api)
{
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    return std::exchange(all.api, api);
}


VolumesByName zen::getVolumesByName(const Zstring& volumeName)
{
    if (volumeName.empty())
        return {};
    const impl::VolumeApi api = getVolumeApi();
    const std::vector<Volume> volumes = getVolumes(api.getDrives(), api.timeLimit);
    const std::vector<impl::LocalDrive> drivesNow = api.getDrives();

    VolumesByName output;
    for (const Volume& volume : volumes)
    {
        if (std::find(drivesNow.begin(), drivesNow.end(), volume.drive) == drivesNow.end())
            continue; //removed meanwhile, maybe replaced by another one

        const Zstring rootPath = utfTo<Zstring>(volume.drive.rootPath);
        if (volume.answered && volume.ec == ERROR_SUCCESS)
        {
            if (equalNativePath(utfTo<Zstring>(volume.name), volumeName))
                output.rootPaths.push_back(rootPath);
        }
        else if (!volume.answered || !isWithoutVolume(volume.ec))
            output.unknownDrives.emplace_back(rootPath, volume.answered ?
                                              L"The name of the volume " + volume.drive.rootPath + L" cannot be read: " + formatSystemError("GetVolumeInformation", static_cast<ErrorCode>(volume.ec)) :
                                              L"The drive " + volume.drive.rootPath + L" does not answer.");
    }
    return output;
}


Zstring zen::getVolumeName(const Zstring& rootPath)
{
    constexpr std::chrono::milliseconds TIME_LIMIT_DISPLAY(500); //called by the GUI thread

    std::vector<impl::LocalDrive> drives = getVolumeApi().getDrives();
    std::erase_if(drives, [&](const impl::LocalDrive& drive) { return !equalNativePath(utfTo<Zstring>(drive.rootPath), rootPath); });

    for (const Volume& volume : getVolumes(drives, TIME_LIMIT_DISPLAY))
        if (volume.answered && volume.ec == ERROR_SUCCESS && !contains(volume.name, L']')) //couldn't be found again
            return utfTo<Zstring>(volume.name);
    return {};
}


std::wstring zen::getUnresolvedPathError(const Zstring& pathPhrase)
{
    const std::wstring name = utfTo<std::wstring>(getNameInBrackets(pathPhrase));
    if (name.empty())
        return startsWith(pathPhrase, Zstr('%')) ?
               L"The special folder macro is not known: " + utfTo<std::wstring>(pathPhrase) :
               L"The volume name is missing: " + utfTo<std::wstring>(pathPhrase);

    const VolumesByName volumes = getVolumesByName(utfTo<Zstring>(name));
    std::wstring drives;
    for (const Zstring& rootPath : volumes.rootPaths)
        drives += (drives.empty() ? L"" : L", ") + utfTo<std::wstring>(rootPath);

    if (volumes.rootPaths.size() > 1)
        return L"Several volumes have the name \"" + name + L"\": " + drives + L"\nRename one of them, or use the drive letter.";

    if (!volumes.unknownDrives.empty())
    {
        std::wstring msg = L"It is not known which drive has the volume name \"" + name + L"\", because a drive did not tell its name:";
        for (const auto& [rootPath, reason] : volumes.unknownDrives)
            msg += L'\n' + reason;
        return msg + L"\nPlease try again, or use the drive letter.";
    }
    if (!drives.empty())
        return L"The volume \"" + name + L"\" was not available before, but is now: " + drives + L"\nPlease try again.";
    return L"There is no local drive with the volume name \"" + name + L"\".";
}
