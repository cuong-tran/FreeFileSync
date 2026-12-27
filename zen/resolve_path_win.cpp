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
#include "build_info.h"

#if defined ZEN_WIN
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


std::wstring getDeviceName(const std::wstring& dosName) //"C:" or "Volume{<GUID>}" => "\Device\HarddiskVolume3"; empty on error
{
    std::wstring buf(1000, L'\0');
    if (::QueryDosDeviceW(dosName.c_str(), buf.data(), static_cast<DWORD>(buf.size())) == 0)
        return {};
    return buf.c_str(); //the first one of several strings
}


/*  Doesn't access the drives, so a hanging one can't block here: GetLogicalDrives(), QueryDosDeviceW() and FindFirstVolumeW() only read what Windows'
    object namespace and mount manager know. GetDriveTypeW() isn't documented to do without an access => readVolumeInfo()                  */
std::vector<impl::LocalDrive> getLocalDrives()
{
    auto getVolumeDevice = [](const std::wstring& volumePath) { return volumePath.size() > 5 ? getDeviceName(volumePath.substr(4, volumePath.size() - 5)) : std::wstring(); };

    std::map<std::wstring /*device*/, std::wstring /*volume path*/> volumePaths;
    {
        wchar_t volumePath[MAX_PATH] = {}; //"\\?\Volume{<GUID>}\"
        const HANDLE hFind = ::FindFirstVolumeW(volumePath, MAX_PATH);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            ZEN_ON_SCOPE_EXIT(::FindVolumeClose(hFind));
            do
                if (const std::wstring device = getVolumeDevice(volumePath);
                    !device.empty())
                {
                    std::wstring& path = volumePaths[device];
                    if (path.empty() || volumePath < path) //several for a device: always take the same one
                        path = volumePath;
                }
            while (::FindNextVolumeW(hFind, volumePath, MAX_PATH));
        }
    }

    std::vector<impl::LocalDrive> output;
    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if ((drives & (1u << i)) != 0)
        {
            const std::wstring driveName{static_cast<wchar_t>(L'A' + i), L':'};
            const std::wstring device = getDeviceName(driveName);

            //"subst X: C:\folder": has the name of the volume of C:, but is no second volume. Network drives: may hang, and have nothing to do with it
            bool isLocal = true;
            for (const wchar_t* prefix : {L"\\??\\", L"\\Device\\Mup", L"\\Device\\LanmanRedirector", L"\\Device\\WebDavRedirector", L"\\Device\\CdRom"})
                if (startsWithAsciiNoCase(device, prefix))
                    isLocal = false;
            if (!isLocal)
                continue;

            std::wstring volumePath; //stays empty on error: don't leave the drive out, it may be the one that is meant
            if (const auto it = volumePaths.find(device); it != volumePaths.end())
            {
                if (getVolumeDevice(it->second) == device) //still? else another disk has got the device number since then, and the letter leads to that one
                    volumePath = it->second;
            }
            else if (!device.empty()) //not known to the mount manager, e.g. some RAM disks and encrypted drives
                volumePath = L"\\\\?\\GLOBALROOT" + device + L'\\';

            output.push_back({driveName + L'\\', volumePath});
        }
    return output;
}


impl::VolumeInfo readVolumeInfo(const std::wstring& volumePath) //may block
{
    ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); //card readers: no "there is no disk in the drive"

    if (const UINT type = ::GetDriveTypeW(volumePath.c_str());
        type == DRIVE_REMOTE || type == DRIVE_CDROM) //of other manufacturers. Unknown types, "no root folder": a drive with a problem => ask
        return {.ec = ERROR_NO_MEDIA_IN_DRIVE}; //no local volume: isWithoutVolume()

    wchar_t name[MAX_PATH + 1] = {};
    DWORD serial = 0;
    if (!::GetVolumeInformationW(volumePath.c_str(), name, MAX_PATH + 1, &serial, nullptr, nullptr, nullptr, 0))
        return {.ec = ::GetLastError()};
    return {.name = name, .serial = serial};
}


bool isWithoutVolume(uint32_t ec) //e.g. an empty card reader. All other errors: there may be a volume, with any name
{
    return ec == ERROR_NOT_READY || ec == ERROR_NO_MEDIA_IN_DRIVE;
}


/*  A thread per volume, because the answer may take long, or never come: a sleeping hard disk needs some seconds, a broken one hangs
    - one question per volume at a time: whoever asks while a drive hangs waits for the same answer, and only until the time limit of the first one,
      so that a hanging drive blocks once, not each time a path is resolved (GUI: for each key; RealTimeSync: each second)
    - no cache: an answer is used by those who have waited for it, and then forgotten                                                      */
struct VolumeQuery
{
    std::chrono::steady_clock::time_point startTime = std::chrono::steady_clock::now();
    std::chrono::milliseconds timeLimit{};
    std::optional<impl::VolumeInfo> answer;
};
struct VolumeQueries
{
    std::mutex lock;
    std::condition_variable answered;
    std::map<std::wstring /*volume path*/, std::shared_ptr<VolumeQuery>> running;
    std::set<std::wstring /*volume path*/> slowVolumes; //the last answer came too late, and was an error: don't wait as long again
    impl::VolumeApi api{getLocalDrives, readVolumeInfo, std::chrono::seconds(10)};
    std::map<Zstring /*volume name*/, std::wstring, LessNativePath> lookupErrors; //the last failed lookup of each name
};
VolumeQueries& getVolumeQueries()
{
    static VolumeQueries& queries = *new VolumeQueries; //never destroyed: a drive may answer while the process ends
    return queries;
}


using VolumeAnswers = std::map<std::wstring /*volume path*/, std::optional<impl::VolumeInfo>>; //no value: no answer in time

VolumeAnswers askVolumes(const std::vector<impl::LocalDrive>& drives, std::chrono::milliseconds timeLimit /*since the start of each question*/, std::chrono::steady_clock::time_point deadline)
{
    VolumeQueries& all = getVolumeQueries();
    std::unique_lock dummy(all.lock);

    std::map<std::wstring, std::shared_ptr<VolumeQuery>> queries;
    for (const impl::LocalDrive& drive : drives)
        if (const std::wstring& volumePath = drive.volumePath;
            !volumePath.empty() && !queries.contains(volumePath))
        {
            auto it = all.running.find(volumePath);
            if (it == all.running.end())
            {
                auto query = std::make_shared<VolumeQuery>();
                query->timeLimit = all.slowVolumes.contains(volumePath) ? all.api.timeLimit / 10 : all.api.timeLimit;

                std::thread([volumePath, query, limit = all.api.timeLimit, readInfo = all.api.readVolumeInfo, &all]
                {
                    const impl::VolumeInfo info = readInfo(volumePath);

                    std::lock_guard dummy2(all.lock);
                    query->answer = info;
                    all.running.erase(volumePath);

                    if (info.ec == ERROR_SUCCESS || isWithoutVolume(info.ec))
                        all.slowVolumes.erase(volumePath);
                    else if (std::chrono::steady_clock::now() > query->startTime + limit)
                        all.slowVolumes.insert(volumePath);
                    all.answered.notify_all();
                }).detach(); //the thread waits for "all.lock" before it needs the entry in "running"
                it = all.running.emplace(volumePath, query).first;
            }
            queries.emplace(volumePath, it->second);
        }

    VolumeAnswers output;
    for (const auto& [volumePath, query] : queries)
    {
        all.answered.wait_until(dummy, std::min(query->startTime + std::min(query->timeLimit, timeLimit), deadline), [&q = *query] { return q.answer.has_value(); });
        output.emplace(volumePath, query->answer);
    }
    return output;
}


impl::VolumeApi getVolumeApi()
{
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    return all.api;
}


/*  Which drive has this volume name? A mirror job deletes files on the drive that is found, so the wrong one is much worse than none. Drives may be
    plugged in, removed or replaced at any time, and a USB disk that wakes up may go away for a moment and come back as another device, or another
    disk may get its letter:
    - A volume is known by its volume path, and its name is read through this path, never through a drive letter, which may lead to another disk by now.
    - All drives are asked twice: the result counts only if nothing has changed from one time to the other, neither the volumes behind the letters
      nor their names, serial numbers and errors. This is also the last check that the letter leads to the volume whose name was read.
    - "doubts": a volume that may have the name (no answer, an error), or that had it for a moment, and then went away or changed. The next lookup
      starts from scratch, and succeeds if things have settled.

    What remains, as for any path with a drive letter:
    - the letter gets another disk after the last check
    - a disk that has its letter only between two looks at the list of drives is never seen
    - a drive that answers "not ready" is taken for an empty one
    - a drive that the mount manager doesn't know has no GUID, only a device number, which another disk may get after it is gone          */
struct VolumeLookup
{
    std::vector<Zstring> rootPaths; //of the volumes with this name
    std::map<Zstring /*root path*/, std::wstring> doubts; //one reason for each drive
};
VolumeLookup lookUpVolume(const Zstring& volumeName)
{
    const impl::VolumeApi api = getVolumeApi();
    const auto deadline = std::chrono::steady_clock::now() + api.timeLimit;

    auto hasName = [&](const std::optional<impl::VolumeInfo>& answer) { return answer && answer->ec == ERROR_SUCCESS && equalNativePath(utfTo<Zstring>(answer->name), volumeName); };
    auto isUnclear = [](const std::optional<impl::VolumeInfo>& answer) { return !answer || (answer->ec != ERROR_SUCCESS && !isWithoutVolume(answer->ec)); };

    std::vector<impl::LocalDrive> drives = api.getDrives();
    VolumeAnswers answers;
    std::vector<std::pair<impl::LocalDrive, std::optional<impl::VolumeInfo>>> candidates; //each time a volume had the name, or may have had it

    bool confirmed = false;
    while (!confirmed)
    {
        const VolumeAnswers answersOld = std::exchange(answers, askVolumes(drives, api.timeLimit, deadline));

        for (const impl::LocalDrive& drive : drives)
        {
            const auto it = answers.find(drive.volumePath);
            const std::optional<impl::VolumeInfo> answer = it != answers.end() ? it->second : std::nullopt; //none if the volume isn't known: e.g. just being removed
            if (hasName(answer) || isUnclear(answer))
                candidates.emplace_back(drive, answer);
        }

        const std::vector<impl::LocalDrive> drivesOld = std::exchange(drives, api.getDrives());
        confirmed = drives == drivesOld && answers == answersOld;

        if (std::any_of(answers.begin(), answers.end(), [](const auto& item) { return !item.second; }) || std::chrono::steady_clock::now() >= deadline)
            break;
    }

    VolumeLookup output;
    std::set<std::wstring> volumePathsFound;
    for (const impl::LocalDrive& drive : drives)
    {
        std::wstring doubt;
        if (drive.volumePath.empty())
            doubt = L"The volume of the drive " + drive.rootPath + L" is not known.";
        else if (const auto it = answers.find(drive.volumePath); it == answers.end())
            doubt = L"The drive " + drive.rootPath + L" has just been connected.";
        else if (!it->second)
            doubt = L"The drive " + drive.rootPath + L" does not answer.";
        else if (isUnclear(it->second))
            doubt = L"The name of the volume " + drive.rootPath + L" cannot be read: " + formatSystemError("GetVolumeInformation", static_cast<ErrorCode>(it->second->ec));
        else if (hasName(it->second) && volumePathsFound.insert(drive.volumePath).second) //two letters for one volume: take the first
            output.rootPaths.push_back(utfTo<Zstring>(drive.rootPath));

        if (!doubt.empty())
            output.doubts.emplace(utfTo<Zstring>(drive.rootPath), doubt);
    }
    for (const auto& [drive, answer] : candidates)
        if (const auto it = answers.find(drive.volumePath);
            std::find(drives.begin(), drives.end(), drive) == drives.end() || it == answers.end() || it->second != answer)
            output.doubts.emplace(utfTo<Zstring>(drive.rootPath), L"The drive " + drive.rootPath + L" has just been removed or replaced.");

    if (!confirmed && output.doubts.empty())
        output.doubts.emplace(Zstring(), L"Drives are being connected or removed at the moment.");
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


impl::VolumeApi zen::impl::setVolumeApi(const VolumeApi& api)
{
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    return std::exchange(all.api, api);
}


std::optional<Zstring> zen::getVolumeByName(const Zstring& volumeName)
{
    if (volumeName.empty())
        return std::nullopt;

    const VolumeLookup lookup = lookUpVolume(volumeName);
    if (lookup.rootPaths.size() == 1 && lookup.doubts.empty())
        return lookup.rootPaths[0];

    const std::wstring name = L'"' + utfTo<std::wstring>(volumeName) + L'"';
    std::wstring msg;
    if (lookup.rootPaths.size() > 1)
    {
        msg = L"Several volumes have the name " + name + L": ";
        for (const Zstring& rootPath : lookup.rootPaths)
            msg += (rootPath == lookup.rootPaths[0] ? L"" : L", ") + utfTo<std::wstring>(rootPath);
        msg += L"\nRename one of them, or use the drive letter.";
    }
    else if (!lookup.doubts.empty())
    {
        msg = L"It is not certain which drive has the volume name " + name + L':';
        for (const auto& [rootPath, reason] : lookup.doubts)
            msg += L'\n' + reason;
        msg += L"\nPlease try again, or use the drive letter."; //don't name the one that was found: it may be the wrong one
    }
    else
        msg = L"There is no local drive with the volume name " + name + L'.';

    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    all.lookupErrors[volumeName] = msg;
    return std::nullopt;
}


Zstring zen::getVolumeName(const Zstring& rootPath)
{
    constexpr std::chrono::milliseconds TIME_LIMIT_DISPLAY(500); //called by the GUI thread, for each folder field

    std::vector<impl::LocalDrive> drives = getVolumeApi().getDrives();
    std::erase_if(drives, [&](const impl::LocalDrive& drive) { return !equalNativePath(utfTo<Zstring>(drive.rootPath), rootPath); });

    for (const auto& [volumePath, answer] : askVolumes(drives, TIME_LIMIT_DISPLAY, std::chrono::steady_clock::now() + TIME_LIMIT_DISPLAY))
        if (answer && answer->ec == ERROR_SUCCESS && !contains(answer->name, L']')) //couldn't be found again
            return utfTo<Zstring>(answer->name);
    return {};
}


std::wstring zen::getUnresolvedPathError(const Zstring& pathPhrase)
{
    const Zstring name = getNameInBrackets(pathPhrase);
    if (name.empty())
        return startsWith(pathPhrase, Zstr('%')) ?
               L"The special folder macro is not known: " + utfTo<std::wstring>(pathPhrase) :
               L"The volume name is missing: " + utfTo<std::wstring>(pathPhrase);

    //the reasons of the lookup that failed: things may have changed since then
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    if (const auto it = all.lookupErrors.find(name); it != all.lookupErrors.end())
        return it->second;
    return L"The volume \"" + utfTo<std::wstring>(name) + L"\" was not found.\nPlease try again."; //"?:\[name]" that doesn't come from a lookup
}
#endif
