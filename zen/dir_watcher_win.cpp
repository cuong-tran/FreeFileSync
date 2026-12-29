// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of dir_watcher.h: ReadDirectoryChangesW (Linux: dir_watcher.cpp, macOS: dir_watcher_mac.cpp)
#include "dir_watcher.h"
#include <cstddef> //offsetof
#include <cstring>
#include <mutex>
#include "file_access.h"
#include "scope_guard.h"
#include "build_info.h"

#if defined ZEN_WIN
#include "win.h"
#include <cfgmgr32.h> //CM_Register_Notification

using namespace zen;

/*  - one overlapped ReadDirectoryChangesW() for the whole tree, including subfolders created later; no thread: fetchChanges() picks up the
      result and starts the next read. Between two reads Windows collects changes in a buffer of its own, of the size of the first read's
    - if that buffer overflows, all its events are lost: reported as "update" of the watched folder (something changed)
    - renaming comes as two events, old and new name: remove + create. Moving to another folder: the same, on the same volume
    - a new file yields "create" and then one or more "update"; each change below a folder also yields FILE_ACTION_MODIFIED for the folder:
      left out, the change itself is reported (inotify doesn't report it, either)
    - names may be the short ones (8.3) if a program used them for the change: converted while the item exists; a removed item can't be
      looked up anymore, and keeps the name that was reported
    - the watched folder itself: removal ends the read with an error. Renaming it (or a parent) is NOT notified: the folder handle follows
      the folder to its new name => check once per second that the path is still the folder being watched
    - the folder handle doesn't prevent the watched folder from being removed or renamed (FILE_SHARE_DELETE), but, like any open handle, it
      does prevent its *parent* folders from being renamed or removed ("access denied"), and "safely removing" its drive
    - "safely remove": Windows asks first (CM_Register_Notification()), on a thread of its own: close the folder handle there, but report the folder as
      unavailable only after the drive is gone or could not be removed. The caller tries to watch the folder again, which would stop the removal */

namespace
{
constexpr std::chrono::seconds BASE_FOLDER_CHECK_INTERVAL(1);
constexpr std::chrono::seconds DRIVE_REMOVAL_TIME_LIMIT(20); //if Windows never tells how it ended

const DWORD CHANGE_BUFFER_SIZE     = 256 * 1024; //non-paged kernel memory => not too big; > 600 changes with names of 200 characters
const DWORD CHANGE_BUFFER_SIZE_NET =  64 * 1024; //limit for network folders: "ERROR_INVALID_PARAMETER when the buffer length is greater than 64 KB"

const DWORD CHANGE_FILTER = FILE_NOTIFY_CHANGE_FILE_NAME |
                            FILE_NOTIFY_CHANGE_DIR_NAME  |
                            FILE_NOTIFY_CHANGE_SIZE      |
                            FILE_NOTIFY_CHANGE_LAST_WRITE; //no attributes, no permissions: neither does the Linux implementation


struct FolderId
{
    ULONGLONG volumeSerial = 0;
    FILE_ID_128 fileId = {};

    bool operator==(const FolderId& other) const { return volumeSerial == other.volumeSerial && std::memcmp(&fileId, &other.fileId, sizeof(fileId)) == 0; }
};


struct FolderInfo
{
    bool isFolder = false;
    std::optional<FolderId> id; //not supported by all file systems
};

std::optional<FolderInfo> getFolderInfo(HANDLE hItem)
{
    FILE_BASIC_INFO basicInfo = {};
    if (!::GetFileInformationByHandleEx(hItem, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
        return std::nullopt;

    FolderInfo output{.isFolder = (basicInfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0};

    if (FILE_ID_INFO idInfo = {};
        ::GetFileInformationByHandleEx(hItem, FileIdInfo, &idInfo, sizeof(idInfo)))
        output.id = FolderId{idInfo.VolumeSerialNumber, idInfo.FileId};
    return output;
}


std::optional<FolderInfo> getFolderInfo(const Zstring& folderPath)
{
    const HANDLE hItem = ::CreateFileW(toWinApiPath(folderPath).c_str(), //LPCWSTR lpFileName
                                       FILE_READ_ATTRIBUTES,             //DWORD dwDesiredAccess
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, //DWORD dwShareMode
                                       nullptr,                          //LPSECURITY_ATTRIBUTES lpSecurityAttributes
                                       OPEN_EXISTING,                    //DWORD dwCreationDisposition
                                       FILE_FLAG_BACKUP_SEMANTICS,       //DWORD dwFlagsAndAttributes; follows symlinks and junctions
                                       nullptr);                         //HANDLE hTemplateFile
    if (hItem == INVALID_HANDLE_VALUE)
        return std::nullopt;
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    return getFolderInfo(hItem);
}


bool isDeviceUnavailable(DWORD ec) //drive or network share is gone
{
    switch (ec)
    {
        case ERROR_NOT_READY:
        case ERROR_BAD_NETPATH:
        case ERROR_DEV_NOT_EXIST:
        case ERROR_UNEXP_NET_ERR:
        case ERROR_NETNAME_DELETED:
        case ERROR_BAD_NET_NAME:
        case ERROR_SEM_TIMEOUT:
        case ERROR_NO_SUCH_DEVICE:
        case ERROR_FILE_INVALID: //volume dismounted
        case ERROR_MEDIA_CHANGED:
        case ERROR_NO_MEDIA_IN_DRIVE:
        case ERROR_DEVICE_NOT_CONNECTED:
        case ERROR_DEVICE_REMOVED:
        case ERROR_NETWORK_UNREACHABLE:
        case ERROR_HOST_UNREACHABLE:
        case ERROR_CONNECTION_ABORTED:
            return true;
        default:
            return false;
    }
}


//the item's name(s) below the watched folder as they are on disk: "FOLDER~1\file.txt" => "folder with long name\file.txt"
std::wstring getLongRelPath(const Zstring& baseDirPath, const std::wstring& relPath)
{
    if (!contains(relPath, L'~'))
        return relPath;

    const std::wstring itemPath = toWinApiPath(appendPath(baseDirPath, utfTo<Zstring>(relPath)));

    std::wstring longPath(32768, L'\0');
    const DWORD charCount = ::GetLongPathNameW(itemPath.c_str(), longPath.data(), static_cast<DWORD>(longPath.size()));
    if (charCount == 0 || charCount >= longPath.size()) //e.g. removed meanwhile
        return relPath;
    longPath.resize(charCount);

    //the base folder's path stays as passed by the caller: take only the components below it (their number doesn't change)
    size_t pos = longPath.size();
    for (auto count = std::count(relPath.begin(), relPath.end(), L'\\') + 1; count > 0; --count)
    {
        if (pos == 0)
            return relPath;
        pos = longPath.rfind(L'\\', pos - 1);
        if (pos == std::wstring::npos)
            return relPath;
    }
    return longPath.substr(pos + 1);
}


void parseChanges(const std::vector<std::byte>& buf, const Zstring& baseDirPath, std::vector<DirWatcher::Change>& output)
{
    const size_t headerSize = offsetof(FILE_NOTIFY_INFORMATION, FileName);

    for (size_t pos = 0; pos + headerSize <= buf.size();)
    {
        FILE_NOTIFY_INFORMATION header = {};
        std::memcpy(&header, buf.data() + pos, headerSize);

        if (header.FileNameLength > buf.size() - pos - headerSize)
            break; //never happens, but don't read behind the buffer

        std::wstring relPath(header.FileNameLength / sizeof(wchar_t), L'\0'); //not null-terminated!
        std::memcpy(relPath.data(), buf.data() + pos + headerSize, relPath.size() * sizeof(wchar_t));

        const Zstring itemPath = appendPath(baseDirPath, utfTo<Zstring>(getLongRelPath(baseDirPath, relPath)));

        switch (header.Action)
        {
            case FILE_ACTION_ADDED:
            case FILE_ACTION_RENAMED_NEW_NAME:
                output.push_back({DirWatcher::ChangeType::create, itemPath});
                break;

            case FILE_ACTION_REMOVED:
            case FILE_ACTION_RENAMED_OLD_NAME:
                output.push_back({DirWatcher::ChangeType::remove, itemPath});
                break;

            case FILE_ACTION_MODIFIED:
            default: //the changes of alternate data streams (FILE_ACTION_*_STREAM) are not part of CHANGE_FILTER
                if (const DWORD attr = ::GetFileAttributesW(toWinApiPath(itemPath).c_str());
                    attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY))
                    ; //see comment above
                else
                    output.push_back({DirWatcher::ChangeType::update, itemPath});
                break;
        }

        if (header.NextEntryOffset == 0)
            break;
        pos += header.NextEntryOffset;
    }
}
}


struct DirWatcher::Impl
{
    ~Impl()
    {
        if (removalNotification)
            ::CM_Unregister_Notification(removalNotification); //waits for a running callback => don't hold "lock"
        stop();
        if (readDone)
            ::CloseHandle(readDone);
    }

    DWORD startRead() //returns error code
    {
        for (;;)
        {
            overlapped = {.hEvent = readDone};
            if (::ReadDirectoryChangesW(hDir,         //HANDLE hDirectory
                                        buf.data(),   //LPVOID lpBuffer
                                        static_cast<DWORD>(buf.size() * sizeof(DWORD)), //DWORD nBufferLength
                                        TRUE,         //BOOL bWatchSubtree
                                        CHANGE_FILTER,//DWORD dwNotifyFilter
                                        nullptr,      //LPDWORD lpBytesReturned
                                        &overlapped,  //LPOVERLAPPED lpOverlapped
                                        nullptr))     //LPOVERLAPPED_COMPLETION_ROUTINE lpCompletionRoutine
            {
                readPending = true;
                return ERROR_SUCCESS;
            }
            const DWORD ec = ::GetLastError();
            if (ec == ERROR_INVALID_PARAMETER && buf.size() * sizeof(DWORD) > CHANGE_BUFFER_SIZE_NET)
                buf.resize(CHANGE_BUFFER_SIZE_NET / sizeof(DWORD));
            else
                return ec;
        }
    }

    void stop() //noexcept
    {
        if (hDir == INVALID_HANDLE_VALUE)
            return;
        if (readPending) //Windows writes into "buf" and "overlapped" until the read has ended!
        {
            ::CancelIoEx(hDir, &overlapped);
            DWORD bytesRead = 0;
            ::GetOverlappedResult(hDir, &overlapped, &bytesRead, TRUE /*bWait*/);
            readPending = false;
        }
        ::CloseHandle(hDir);
        hDir = INVALID_HANDLE_VALUE;
    }

    static DWORD CALLBACK onDeviceEvent(HCMNOTIFICATION, void* context, CM_NOTIFY_ACTION action, CM_NOTIFY_EVENT_DATA*, DWORD) //on a thread of the system
    {
        Impl& impl = *static_cast<Impl*>(context);
        std::lock_guard dummy(impl.lock);

        if (action == CM_NOTIFY_ACTION_DEVICEQUERYREMOVE) //another program may still refuse
        {
            impl.stop();
            impl.removal = Removal::requested;
            impl.removalTime = std::chrono::steady_clock::now();
        }
        else if (action == CM_NOTIFY_ACTION_DEVICEQUERYREMOVEFAILED || action == CM_NOTIFY_ACTION_DEVICEREMOVECOMPLETE)
            if (impl.removal == Removal::requested)
                impl.removal = Removal::ended;
        return ERROR_SUCCESS; //nothing against it
    }

    std::mutex lock; //all below: onDeviceEvent()

    HCMNOTIFICATION removalNotification = nullptr; //set before the first fetchChanges()
    enum class Removal { none, requested, ended } removal = Removal::none; //"safely remove" of the drive
    std::chrono::steady_clock::time_point removalTime;

    HANDLE hDir = INVALID_HANDLE_VALUE; //neither handle is inheritable => no lockFdInheritance() needed
    HANDLE readDone = nullptr;          //manual-reset event
    OVERLAPPED overlapped = {};
    std::vector<DWORD> buf; //"must be DWORD-aligned"
    bool readPending = false;

    std::optional<FolderId> folderId; //not bound: can't be used to recognize the folder
    std::chrono::steady_clock::time_point lastBaseCheck = std::chrono::steady_clock::now();

    //the watch has ended:
    bool baseFolderUnavailable = false;
    std::optional<FileError> watchError;
};


DirWatcher::DirWatcher(const Zstring& dirPath) : //throw FileError
    baseDirPath_(dirPath),
    pimpl_(std::make_unique<Impl>())
{
    const std::wstring errorMsg = replaceCpy(_("Cannot monitor directory %x."), L"%x", fmtPath(baseDirPath_));

    pimpl_->readDone = ::CreateEventW(nullptr, //LPSECURITY_ATTRIBUTES lpEventAttributes
                                      TRUE,    //BOOL bManualReset
                                      FALSE,   //BOOL bInitialState
                                      nullptr);//LPCWSTR lpName
    if (!pimpl_->readDone)
        THROW_LAST_FILE_ERROR(errorMsg, "CreateEvent");

    pimpl_->hDir = ::CreateFileW(toWinApiPath(baseDirPath_).c_str(), //LPCWSTR lpFileName
                                 FILE_LIST_DIRECTORY,                //DWORD dwDesiredAccess
                                 FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, //DWORD dwShareMode
                                 nullptr,                            //LPSECURITY_ATTRIBUTES lpSecurityAttributes
                                 OPEN_EXISTING,                      //DWORD dwCreationDisposition
                                 FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, //DWORD dwFlagsAndAttributes; follows symlinks and junctions
                                 nullptr);                           //HANDLE hTemplateFile
    if (pimpl_->hDir == INVALID_HANDLE_VALUE)
        THROW_LAST_FILE_ERROR(errorMsg, "CreateFile");

    const std::optional<FolderInfo> folderInfo = getFolderInfo(pimpl_->hDir);
    if (folderInfo && !folderInfo->isFolder)
        throw FileError(errorMsg, formatSystemError("CreateFile", static_cast<ErrorCode>(ERROR_DIRECTORY)));

    //some network drives make up IDs each time a folder is opened: don't take that for another folder
    if (folderInfo && folderInfo->id)
        if (const std::optional<FolderInfo> folderInfo2 = getFolderInfo(baseDirPath_);
            folderInfo2 && folderInfo2->id == folderInfo->id)
            pimpl_->folderId = folderInfo->id;

    pimpl_->buf.resize(CHANGE_BUFFER_SIZE / sizeof(DWORD));

    if (const DWORD ec = pimpl_->startRead();
        ec != ERROR_SUCCESS)
        throw FileError(errorMsg, formatSystemError("ReadDirectoryChangesW", ec));

    //not supported, e.g. by network folders: watch without; the drive just can't be "safely removed" then
    CM_NOTIFY_FILTER filter = {};
    filter.cbSize = sizeof(filter);
    filter.FilterType = CM_NOTIFY_FILTER_TYPE_DEVICEHANDLE;
    filter.u.DeviceHandle.hTarget = pimpl_->hDir;
    if (HCMNOTIFICATION notification = nullptr;
        ::CM_Register_Notification(&filter, pimpl_.get(), Impl::onDeviceEvent, &notification) == CR_SUCCESS)
        pimpl_->removalNotification = notification;
}


DirWatcher::~DirWatcher() {}


std::vector<DirWatcher::Change> DirWatcher::fetchChanges(const std::function<void()>& requestUiUpdate, std::chrono::milliseconds cbInterval) //throw FileError
{
    std::lock_guard dummy(pimpl_->lock);

    if (pimpl_->removal != Impl::Removal::none && !pimpl_->baseFolderUnavailable)
    {
        if (pimpl_->removal == Impl::Removal::requested && std::chrono::steady_clock::now() < pimpl_->removalTime + DRIVE_REMOVAL_TIME_LIMIT)
            return {}; //don't touch the drive
        pimpl_->baseFolderUnavailable = true;
    }

    if (pimpl_->watchError) //the watch doesn't come back: the caller has to start a new one
        throw* pimpl_->watchError;
    if (pimpl_->baseFolderUnavailable)
        return {{ChangeType::baseFolderUnavailable, baseDirPath_}};

    auto isBaseFolderWatched = [&] //the path (still) leads to the folder being watched
    {
        const std::optional<FolderInfo> folderInfo = getFolderInfo(baseDirPath_);
        return folderInfo && folderInfo->isFolder &&
               (!pimpl_->folderId || !folderInfo->id || *folderInfo->id == *pimpl_->folderId);
    };

    std::vector<Change> output;

    auto onBaseFolderUnavailable = [&]
    {
        pimpl_->stop(); //release the folder: Windows may keep the name of a removed folder as long as there is an open handle
        pimpl_->baseFolderUnavailable = true;
        output.push_back({ChangeType::baseFolderUnavailable, baseDirPath_});
    };

    auto onReadError = [&](const char* functionName, DWORD ec) //throw FileError
    {
        if (isDeviceUnavailable(ec) || !isBaseFolderWatched()) //e.g. ERROR_ACCESS_DENIED: folder was removed
            onBaseFolderUnavailable();
        else //e.g. the network drive doesn't support notifications
        {
            pimpl_->stop();
            pimpl_->watchError = FileError(replaceCpy(_("Cannot monitor directory %x."), L"%x", fmtPath(baseDirPath_)), formatSystemError(functionName, ec));
            throw* pimpl_->watchError;
        }
    };

    for (int i = 0; i < 100; ++i) //read what is there, but do come back if changes never stop coming in
    {
        DWORD bytesRead = 0;
        DWORD ec = ERROR_SUCCESS;
        if (!::GetOverlappedResult(pimpl_->hDir, &pimpl_->overlapped, &bytesRead, FALSE /*bWait*/))
        {
            ec = ::GetLastError();
            if (ec == ERROR_IO_INCOMPLETE)
                break; //nothing (more) to report
        }
        pimpl_->readPending = false;

        std::vector<std::byte> changesBuf;
        if (ec == ERROR_SUCCESS && bytesRead > 0)
        {
            changesBuf.resize(std::min<size_t>(bytesRead, pimpl_->buf.size() * sizeof(DWORD)));
            std::memcpy(changesBuf.data(), pimpl_->buf.data(), changesBuf.size());
        }
        else if (ec == ERROR_SUCCESS ||           //buffer overflow: "the entire contents of the buffer are discarded, and [bytesRead] is zero"
                 ec == ERROR_NOTIFY_ENUM_DIR ||   //
                 ec == ERROR_OPERATION_ABORTED)   //the thread that started the read has ended
            output.push_back({ChangeType::update, baseDirPath_});
        else
        {
            onReadError("ReadDirectoryChangesW", ec); //throw FileError
            return output;
        }

        const DWORD ecStart = pimpl_->startRead(); //first of all: keep the time without a pending read short
        parseChanges(changesBuf, baseDirPath_, output);

        if (ecStart == ERROR_NOTIFY_ENUM_DIR)
        {
            output.push_back({ChangeType::update, baseDirPath_});
            if (const DWORD ecStart2 = pimpl_->startRead();
                ecStart2 != ERROR_SUCCESS)
            {
                onReadError("ReadDirectoryChangesW", ecStart2); //throw FileError
                return output;
            }
        }
        else if (ecStart != ERROR_SUCCESS)
        {
            onReadError("ReadDirectoryChangesW", ecStart); //throw FileError
            return output;
        }
    }

    if (const auto now = std::chrono::steady_clock::now();
        now >= pimpl_->lastBaseCheck + BASE_FOLDER_CHECK_INTERVAL)
    {
        pimpl_->lastBaseCheck = now;
        if (!isBaseFolderWatched())
            onBaseFolderUnavailable();
    }
    return output;
}
#endif
