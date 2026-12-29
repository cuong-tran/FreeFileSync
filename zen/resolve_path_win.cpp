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
    std::set<std::wstring> devicesWithLetter;
    const DWORD drives = ::GetLogicalDrives();
    for (int i = 0; i < 26; ++i)
        if ((drives & (1u << i)) != 0)
        {
            const std::wstring driveName{static_cast<wchar_t>(L'A' + i), L':'};
            const std::wstring device = getDeviceName(driveName);

            devicesWithLetter.insert(device);

            //"subst X: C:\folder": has the name of the volume of C:, but is no second volume. Network drives: may hang, and have nothing to do with it
            bool isLocal = !contains(device, L"\\;"); //"\Device\<redirector>\;Z:<session>\server\share"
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
            else if (!device.empty() && !startsWithAsciiNoCase(device, L"\\Device\\HarddiskVolume")) //not known to the mount manager, e.g. some RAM disks and encrypted drives
                volumePath = L"\\\\?\\GLOBALROOT" + device + L'\\'; //HarddiskVolume<number>: just connected, will have a GUID

            output.push_back({driveName + L'\\', volumePath});
        }

    for (const auto& [device, volumePath] : volumePaths)
        if (!devicesWithLetter.contains(device) && !startsWithAsciiNoCase(device, L"\\Device\\CdRom"))
            output.push_back({L"", volumePath});
    return output;
}


impl::VolumeInfo readVolumeInfo(const std::wstring& volumePath) //may block
{
    ::SetThreadErrorMode(SEM_FAILCRITICALERRORS, nullptr); //card readers: no "there is no disk in the drive"

    const UINT type = ::GetDriveTypeW(volumePath.c_str());
    if (type == DRIVE_REMOTE || type == DRIVE_CDROM) //of other manufacturers. Unknown types, "no root folder": a drive with a problem => ask
        return {.ec = ERROR_NO_MEDIA_IN_DRIVE, .removable = true}; //no local volume: isWithoutVolume()

    wchar_t name[MAX_PATH + 1] = {};
    DWORD serial = 0;
    if (!::GetVolumeInformationW(volumePath.c_str(), name, MAX_PATH + 1, &serial, nullptr, nullptr, nullptr, 0))
    {
        const DWORD ec = ::GetLastError();
        return {.ec = ec != ERROR_SUCCESS ? ec : ERROR_GEN_FAILURE, .removable = type == DRIVE_REMOVABLE};
    }
    return {.removable = type == DRIVE_REMOVABLE, .name = name, .serial = serial};
}


//e.g. an empty card reader. All other errors: there may be a volume, with any name. Also "not ready" of a hard disk: it may be starting
bool isWithoutVolume(const impl::VolumeInfo& info)
{
    return info.removable && (info.ec == ERROR_NOT_READY || info.ec == ERROR_NO_MEDIA_IN_DRIVE);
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

                    if (info.ec == ERROR_SUCCESS || isWithoutVolume(info))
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


std::wstring replaceName(const std::wstring& text, const std::wstring& name) { return replaceCpy(text, L"%x", name); }


/*  Which drive has this volume name? A mirror job deletes files on the drive that is found, so the wrong one is much worse than none. Drives may be
    plugged in, removed or replaced at any time, and a USB disk that wakes up may go away for a moment and come back as another device, or another
    disk may get its letter:
    - A volume is known by its volume path, and its name is read through this path, never through a drive letter, which may lead to another disk by now.
    - All drives are asked, and the list of drives must be the same afterwards (else: ask again).
    - The one that was found is confirmed: all volumes are asked once more, then the one that was found, last the list of drives. All are awake now
      and have to answer quickly. Everything must be as before, also serial numbers: a card reader keeps its volume path when another card is put in.
    - "doubts": a volume that may have the name (no answer, an error), or that had it for a moment, and then went away or changed. The next lookup
      starts from scratch, and succeeds if things have settled.

    What remains:
    - the letter gets another disk, or the drive another card, after the last check: as for any path with a drive letter
    - a disk that has its letter only between two looks at the list of drives is never seen
    - another card with this name that is put into a drive after its second answer: some milliseconds, at most twice the quick time limit
    - a volume without drive letter (not assigned, or mounted in a folder) counts if it has the name, but is ignored if it doesn't answer at once or
      with an error: system partitions must not get in the way
    - a drive that the mount manager doesn't know has no GUID, only a device name, which another one may get after it is gone
    - FindFirstVolumeW() and QueryDosDeviceW() are called without time limit: whether they can block for a broken disk isn't documented       */
struct VolumeLookup
{
    std::vector<Zstring> rootPaths; //of the volumes with this name
    bool foundWithoutLetter = false; //one more volume with this name
    std::map<Zstring /*root path*/, std::wstring> doubts; //one reason for each drive
};
VolumeLookup lookUpVolume(const Zstring& volumeName)
{
    const impl::VolumeApi api = getVolumeApi();
    const auto deadline = std::chrono::steady_clock::now() + api.timeLimit;
    const std::chrono::milliseconds timeLimitQuick = api.timeLimit / 20;

    auto hasName = [&](const std::optional<impl::VolumeInfo>& answer) { return answer && answer->ec == ERROR_SUCCESS && equalNativePath(utfTo<Zstring>(answer->name), volumeName); };
    auto isUnclear = [](const std::optional<impl::VolumeInfo>& answer) { return !answer || (answer->ec != ERROR_SUCCESS && !isWithoutVolume(*answer)); };

    auto getAnswer = [](const VolumeAnswers& answers, const impl::LocalDrive& drive) -> std::optional<impl::VolumeInfo>
    {
        const auto it = answers.find(drive.volumePath);
        return it != answers.end() ? it->second : std::nullopt; //also if the volume isn't known: e.g. just being removed
    };
    auto getWithLetter = [](std::vector<impl::LocalDrive> drives)
    {
        std::erase_if(drives, [](const impl::LocalDrive& drive) { return drive.rootPath.empty(); });
        return drives;
    };

    VolumeLookup output;
    auto addDoubt = [&](const impl::LocalDrive& drive, const std::wstring& text, const std::wstring& details = {})
    {
        output.doubts.emplace(utfTo<Zstring>(drive.rootPath), replaceName(text, drive.rootPath) + details);
    };

    std::vector<impl::LocalDrive> drivesAll = api.getDrives();
    std::vector<impl::LocalDrive> drives = getWithLetter(drivesAll);
    VolumeAnswers answers;
    std::vector<std::pair<impl::LocalDrive, std::optional<impl::VolumeInfo>>> candidates; //each time a volume had the name, or may have had it

    for (;;)
    {
        answers = askVolumes(drives, api.timeLimit, deadline);

        for (const impl::LocalDrive& drive : drives)
            if (const std::optional<impl::VolumeInfo> answer = getAnswer(answers, drive);
                hasName(answer) || isUnclear(answer))
                candidates.emplace_back(drive, answer);

        const std::vector<impl::LocalDrive> drivesOld = std::exchange(drivesAll, api.getDrives());
        drives = getWithLetter(drivesAll);
        if (drivesAll == drivesOld)
            break;
        if (std::any_of(answers.begin(), answers.end(), [](const auto& item) { return !item.second; }) || std::chrono::steady_clock::now() >= deadline)
        {
            output.doubts.emplace(Zstring(), _("Drives are being connected or removed at the moment."));
            break;
        }
    }

    impl::LocalDrive driveFound;
    std::set<std::wstring> volumePathsFound;
    for (const impl::LocalDrive& drive : drives)
        if (drive.volumePath.empty())
            addDoubt(drive, _("The volume of the drive %x is not known."));
        else if (!answers.contains(drive.volumePath))
            addDoubt(drive, _("The drive %x has just been connected."));
        else if (const std::optional<impl::VolumeInfo> answer = getAnswer(answers, drive); !answer)
            addDoubt(drive, _("The drive %x does not answer."));
        else if (isUnclear(answer))
            addDoubt(drive, _("The name of the volume %x cannot be read."), L' ' + formatSystemError("GetVolumeInformation", static_cast<ErrorCode>(answer->ec)));
        else if (hasName(answer) && volumePathsFound.insert(drive.volumePath).second) //two letters for one volume: take the first
        {
            output.rootPaths.push_back(utfTo<Zstring>(drive.rootPath));
            driveFound = drive;
        }

    const std::wstring textReplaced = _("The drive %x has just been removed or replaced.");
    for (const auto& [drive, answer] : candidates)
        if (std::find(drives.begin(), drives.end(), drive) == drives.end() || getAnswer(answers, drive) != answer)
            addDoubt(drive, textReplaced);

    if (output.rootPaths.size() == 1 && output.doubts.empty()) //confirm
    {
        const VolumeAnswers answers2 = askVolumes(drivesAll, timeLimitQuick, std::chrono::steady_clock::now() + timeLimitQuick);
        for (const impl::LocalDrive& drive : drivesAll)
            if (const std::optional<impl::VolumeInfo> answer = getAnswer(answers2, drive);
                drive.rootPath.empty())
            {
                if (hasName(answer))
                    output.foundWithoutLetter = true;
            }
            else if (!answer) //e.g. a drive that was empty before, and is reading a card now
                addDoubt(drive, _("The drive %x does not answer."));
            else if (answer != getAnswer(answers, drive))
                addDoubt(drive, textReplaced);

        if (getAnswer(askVolumes({driveFound}, timeLimitQuick, std::chrono::steady_clock::now() + timeLimitQuick), driveFound) != getAnswer(answers, driveFound))
            addDoubt(driveFound, textReplaced);

        if (api.getDrives() != drivesAll)
            output.doubts.emplace(Zstring(), _("Drives are being connected or removed at the moment."));
    }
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
    if (lookup.rootPaths.size() == 1 && !lookup.foundWithoutLetter && lookup.doubts.empty())
        return lookup.rootPaths[0];

    const std::wstring name = L'"' + utfTo<std::wstring>(volumeName) + L'"';
    std::wstring msg;
    if (lookup.rootPaths.size() > 1 || lookup.foundWithoutLetter)
    {
        msg = replaceName(_("Several volumes have the name %x:"), name);
        for (const Zstring& rootPath : lookup.rootPaths)
            msg += (rootPath == lookup.rootPaths[0] ? L" " : L", ") + utfTo<std::wstring>(rootPath);
        if (lookup.foundWithoutLetter)
            msg += L", " + _("a volume without drive letter");
        msg += L'\n' + _("Rename one of them, or use the drive letter.");
    }
    else if (!lookup.doubts.empty())
    {
        msg = replaceName(_("It is not certain which drive has the volume name %x:"), name);
        for (const auto& [rootPath, reason] : lookup.doubts)
            msg += L'\n' + reason;
        msg += L'\n' + _("Please try again, or use the drive letter."); //don't name the one that was found: it may be the wrong one
    }
    else
        msg = replaceName(_("There is no local drive with the volume name %x."), name);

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
               _("The special folder macro is not known:") + L' ' + utfTo<std::wstring>(pathPhrase) :
               _("The volume name is missing:") + L' ' + utfTo<std::wstring>(pathPhrase);

    //the reasons of the lookup that failed: things may have changed since then
    VolumeQueries& all = getVolumeQueries();
    std::lock_guard dummy(all.lock);
    if (const auto it = all.lookupErrors.find(name); it != all.lookupErrors.end())
        return it->second;
    return replaceName(_("The volume %x was not found."), L'"' + utfTo<std::wstring>(name) + L'"') + L'\n' + _("Please try again, or use the drive letter."); //"?:\[name]" that doesn't come from a lookup
}
#endif
