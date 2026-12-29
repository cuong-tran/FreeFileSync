// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "native.h"
#include <zen/file_access.h>
#include <zen/symlink_target.h>
#include <zen/file_io.h>
#include <zen/stl_tools.h>
#include <zen/resolve_path.h>
#if defined ZEN_WIN
    #include <zen/resolve_path_win.h> //getUnresolvedPathError
#endif
#include <zen/recycler.h>
#include <zen/thread.h>
#include <zen/guid.h>
#include <zen/crc.h>
#include <set> //hideAppleDoubleCompanions()
#include "abstract_impl.h"
#include "../base/icon_loader.h"

#include <zen/build_info.h>
#if defined ZEN_LINUX
    #include <sys/vfs.h> //statfs
#elif defined ZEN_MAC
    #include <sys/mount.h> //statfs
    #include <unistd.h> //pread
    #include <cstring> //memcmp: isAppleDoubleFile()
#elif defined ZEN_WIN
    #include <zen/win.h>
    #include <zen/file_traverser.h>
#endif

#if !defined ZEN_WIN
    #include <sys/stat.h>
    #include <dirent.h>
    #include <fcntl.h> //fallocate, fcntl
#endif

#if defined ZEN_MAC && !defined st_mtim
    #define st_mtim st_mtimespec //macOS names the nanosecond time stamps of struct stat st_*timespec (as in zen/file_access.cpp)
#endif

using namespace zen;
using namespace fff;
using AFS = AbstractFileSystem;


namespace
{

void initComForThread() //throw FileError
{
}

//====================================================================================================
//====================================================================================================

//persistent + unique (relative to volume) or 0!
inline
AFS::FingerPrint getFileFingerprint(FileIndex fileIndex)
{
    static_assert(sizeof(fileIndex) == sizeof(AFS::FingerPrint));
    return fileIndex; //== 0 if not supported
    //Windows: BY_HANDLE_FILE_INFORMATION's file index == FILE_ID_BOTH_DIR_INFO::FileId (NTFS: file reference number, kept on rename)
    /*  File details
        ------------
            st_mtim      (Linux)
            st_mtimespec (macOS): nanosecond-precision for improved uniqueness?
                          => essentially unknown after file copy (e.g. to FAT) without extra directory traversal :(

            macOS st_birthtimespec: "if not supported by file system, holds the ctime instead"
                                    ctime: inode modification time => changed on* rename*! => FU...

        Volume details
        --------------
            st_dev: "st_dev value is not necessarily consistent across reboots or system crashes" https://freefilesync.org/forum/viewtopic.php?t=8054
                    only locally unique and depends on device mount point! => FU...

            f_fsid: "Some operating systems use the device number..." => fuck!
                    "Several OSes restrict giving out the f_fsid field to the superuser only"

            f_bsize  macOS: "fundamental file system block size"
                     Linux: "optimal transfer block size" -> no! for all intents and purposes this *is* the "fundamental file system block size": https://stackoverflow.com/a/54835515
            f_blocks => meh...

            f_type Linux: documented values, nice! https://linux.die.net/man/2/statfs
                    macOS: - not stable between macOS releases: https://developer.apple.com/forums/thread/87745
                            - Apple docs say: "generally not a useful value"
                            - f_fstypename can be used as alternative

            DADiskGetBSDName(): macOS only           */
}


struct NativeFileInfo
{
    FileTimeNative modTime;
    uint64_t fileSize;
    AFS::FingerPrint filePrint;
};
NativeFileInfo getNativeFileInfo(FileBase& file) //throw FileError
{
#if defined ZEN_WIN
    const BY_HANDLE_FILE_INFORMATION& fileInfo = file.getStatBuffered(); //throw FileError
    return
    {
        fileInfo.ftLastWriteTime,
        (static_cast<uint64_t>(fileInfo.nFileSizeHigh) << 32) | fileInfo.nFileSizeLow,
        getFileFingerprint((static_cast<uint64_t>(fileInfo.nFileIndexHigh) << 32) | fileInfo.nFileIndexLow)
    };
#else
    const struct stat& fileInfo = file.getStatBuffered(); //throw FileError
    return
    {
        fileInfo.st_mtim,
        makeUnsigned(fileInfo.st_size),
        getFileFingerprint(fileInfo.st_ino)
    };
#endif
}


#if !defined ZEN_WIN
struct FsItem
{
    Zstring itemName;
};


#if defined ZEN_MAC
/*  AppleDouble companions: a volume without native extended attributes (FAT, exFAT, many SMB/NFS shares) keeps the attributes of
    an item "X" in a file "._X" next to it. Such a "._X" is not an item but part of "X": the kernel shows its content as X's
    attributes and renames, moves and removes it together with X (measured on macOS 27.2 for files, folders and symlinks on FAT
    and exFAT, also rmdir of a folder whose only entries are companions). So it is not reported if
        - X exists in the same folder (names compared byte-wise),
        - the volume is known to keep extended attributes only so (unknown capabilities: everything is listed), and
        - "._X" really is an AppleDouble file: a regular file (no symlink followed) whose header has the AppleDouble magic and
          version 2 (00 05 16 07 00 02 00 00); one that can't be opened or read is listed.
    Everything else stays a normal item, visible and deletable: orphans ("._X" without X, "._" alone), and a user's own file
    named "._X" next to X that is no AppleDouble file. Volumes with native extended attributes (APFS, HFS+) show everything.
    Why it matters: macOS 13+ gives every item a provenance-tracked process creates (one started by a tagged program, e.g. a
    downloaded app the user opened, or Homebrew's programs) the attribute com.apple.provenance; on such a volume that is a "._X"
    file for each file and folder FreeFileSync creates there, which the next comparison would show as target-only items. The
    process can't remove the attribute (removexattr() succeeds and changes nothing, macOS 27.2).
    Cost: one open() and an 8-byte read per candidate (a "._X" next to an X on such a volume), nothing for other entries.
    Not solved: a "._X" next to X on a volume with native attributes (a real AppleDouble file unpacked from an archive made on
    a Mac, or any file of that name) is an ordinary file there, but on a FAT/exFAT target that name is X's attribute store: a
    provenance-tracked process (a downloaded FreeFileSync is one) can't put it there ("name already used", macOS 27.2), and
    writing X there replaces it; it shows as a difference on each comparison (CONTRIBUTING.md: exclude filter entry). */
bool isAppleDoubleFile(int dirFd, const char* itemName) //nothrow
{
    struct stat itemInfo = {};
    if (::fstatat(dirFd, itemName, &itemInfo, AT_SYMLINK_NOFOLLOW) != 0 || !S_ISREG(itemInfo.st_mode))
        return false; //no device or FIFO is opened
    //O_NOFOLLOW: no symlink put in place meanwhile is followed; O_NONBLOCK: nor does a FIFO put in place block the traversal
    const int fd = ::openat(dirFd, itemName, O_RDONLY | O_NOFOLLOW | O_CLOEXEC | O_NONBLOCK);
    if (fd == -1)
        return false;
    ZEN_ON_SCOPE_EXIT(::close(fd));
    if (::fstat(fd, &itemInfo) != 0 || !S_ISREG(itemInfo.st_mode))
        return false;

    const unsigned char appleDoubleHeader[] = {0x00, 0x05, 0x16, 0x07, /*magic*/ 0x00, 0x02, 0x00, 0x00 /*version 2*/};
    unsigned char header[sizeof(appleDoubleHeader)] = {};
    ssize_t bytesRead = 0;
    do
        bytesRead = ::pread(fd, header, sizeof(header), 0);
    while (bytesRead == -1 && errno == EINTR);
    return bytesRead == static_cast<ssize_t>(sizeof(header)) && std::memcmp(header, appleDoubleHeader, sizeof(header)) == 0;
}


void hideAppleDoubleCompanions(std::vector<FsItem>& items, int dirFd) //nothrow
{
    const auto isCandidateName = [](const Zstring& itemName) { return itemName.size() > 2 && startsWith(itemName, Zstr("._")); };
    if (std::none_of(items.begin(), items.end(), [&](const FsItem& item) { return isCandidateName(item.itemName); }))
        return;
    if (storesExtendedAttributesNatively(dirFd)) //nothrow
        return;

    std::set<Zstring> names;
    for (const FsItem& item : items)
        names.insert(item.itemName);

    std::erase_if(items, [&](const FsItem& item)
    {
        return isCandidateName(item.itemName) &&
               names.contains(Zstring(item.itemName.c_str() + 2, item.itemName.size() - 2)) &&
               isAppleDoubleFile(dirFd, item.itemName.c_str()); //nothrow
    });
}
#endif


std::vector<FsItem> getDirContentFlat(const Zstring& dirPath) //throw FileError
{
    //no need to check for endless recursion:
    //1. Linux has a fixed limit on the number of symbolic links in a path
    //2. fails with "too many open files" or "path too long" before reaching stack overflow

    DIR* folder = ::opendir(dirPath.c_str()); //directory must NOT end with path separator, except "/"
    if (!folder)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot open directory %x."), L"%x", fmtPath(dirPath)), "opendir");
    ZEN_ON_SCOPE_EXIT(::closedir(folder)); //never close nullptr handles! -> crash

    std::vector<FsItem> output;
    for (;;)
    {
        /* Linux: https://man7.org/linux/man-pages/man3/readdir_r.3.html
                "It is recommended that applications use readdir(3) instead of readdir_r"
                "... in modern implementations (including the glibc implementation), concurrent calls to readdir(3) that specify different directory streams are thread-safe"

           macOS: - libc: readdir thread-safe already in code from 2000: https://opensource.apple.com/source/Libc/Libc-166/gen.subproj/readdir.c.auto.html
                  - and in the latest version from 2017:                 https://opensource.apple.com/source/Libc/Libc-1244.30.3/gen/FreeBSD/readdir.c.auto.html                   */
        errno = 0;
        const dirent* dirEntry = ::readdir(folder);
        if (!dirEntry)
        {
            if (errno == 0) //errno left unchanged => no more items
            {
#if defined ZEN_MAC
                hideAppleDoubleCompanions(output, ::dirfd(folder)); //nothrow
#endif
                return output;
            }

            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), "readdir");
            //don't retry but restart dir traversal on error! https://devblogs.microsoft.com/oldnewthing/20140612-00/?p=753
        }

        const char* itemNameRaw = dirEntry->d_name;

        //skip "." and ".."
        if (itemNameRaw[0] == '.' &&
            (itemNameRaw[1] == 0 || (itemNameRaw[1] == '.' && itemNameRaw[2] == 0)))
            continue;

        if (itemNameRaw[0] == 0) //show error instead of endless recursion!!!
            throw FileError(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("readdir", L"", L"Folder contains an item without name."));

        output.push_back({itemNameRaw});

        /* Unicode normalization is file-system-dependent:

               OS                 Accepts   Gives back
               ----------         -------   ----------
               macOS (HFS+)         all        NFD
               Linux                all      <input>
               Windows (NTFS, FAT)  all      <input>

            some file systems return precomposed others decomposed UTF8: https://developer.apple.com/library/archive/qa/qa1173/_index.html
                  - OS X edit controls and text fields may return precomposed UTF as directly received by keyboard or decomposed UTF that was copy & pasted!
                  - Posix APIs require decomposed form: https://freefilesync.org/forum/viewtopic.php?t=2480

            => General recommendation: always preserve input UNCHANGED (both unicode normalization and case sensitivity)
            => normalize only when needed during string comparison

            Create sample files on Linux: touch  decomposed-$'\x6f\xcc\x81'.txt
                                          touch precomposed-$'\xc3\xb3'.txt

            - list file name hex chars in terminal:  ls | od -c -t x1

            - SMB sharing case-sensitive or NFD file names is fundamentally broken on macOS:
                => the macOS SMB manager internally buffers file names as case-insensitive and NFC (= just like NTFS on Windows)
                => test: create SMB share from Linux => *boom* on macOS: "Error Code 2: No such file or directory [lstat]"
                    or WORSE: folders "test" and "Test" *both* incorrectly return the content of one of the two
                => Update 2020-04-24: converting to NFC doesn't help: both NFD/NFC forms fail(ENOENT) lstat in FFS, AS WELL AS IN FINDER (silently skipped!) => macOS bug!         */
    }
}
#endif


struct FsItemDetails
{
    ItemType type;
    time_t   modTime; //number of seconds since Jan. 1st 1970 GMT
    uint64_t fileSize; //unit: bytes!
    AFS::FingerPrint filePrint;
};
#if defined ZEN_WIN
FsItemDetails getItemDetailsImpl(const Zstring& itemPath, bool followSymlink) //throw SysError
{
    const HANDLE hItem = ::CreateFileW(toWinApiPath(itemPath).c_str(), //LPCWSTR lpFileName
                                       FILE_READ_ATTRIBUTES,           //DWORD dwDesiredAccess
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, //DWORD dwShareMode
                                       nullptr,                        //LPSECURITY_ATTRIBUTES lpSecurityAttributes
                                       OPEN_EXISTING,                  //DWORD dwCreationDisposition
                                       FILE_FLAG_BACKUP_SEMANTICS /*needed for folders*/ | (followSymlink ? 0 : FILE_FLAG_OPEN_REPARSE_POINT), //DWORD dwFlagsAndAttributes
                                       nullptr);                       //HANDLE hTemplateFile
    if (hItem == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    BY_HANDLE_FILE_INFORMATION itemInfo = {};
    if (!::GetFileInformationByHandle(hItem, &itemInfo))
        THROW_LAST_SYS_ERROR("GetFileInformationByHandle");

    const ItemType type = [&]
    {
        if (!followSymlink && (itemInfo.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT))
        {
            FILE_ATTRIBUTE_TAG_INFO tagInfo = {};
            if (!::GetFileInformationByHandleEx(hItem, FileAttributeTagInfo, &tagInfo, sizeof(tagInfo)))
                THROW_LAST_SYS_ERROR("GetFileInformationByHandleEx(FileAttributeTagInfo)");
            //others (cloud files, deduplication...) are the files and folders they look like: see zen/file_traverser_win.cpp
            if (tagInfo.ReparseTag == IO_REPARSE_TAG_SYMLINK || tagInfo.ReparseTag == IO_REPARSE_TAG_MOUNT_POINT)
                return ItemType::symlink;
        }
        return itemInfo.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? ItemType::folder : ItemType::file;
    }();

    return {type,
            nativeFileTimeToTimeT(itemInfo.ftLastWriteTime),
            (static_cast<uint64_t>(itemInfo.nFileSizeHigh) << 32) | itemInfo.nFileSizeLow,
            type == ItemType::folder ? 0 : getFileFingerprint((static_cast<uint64_t>(itemInfo.nFileIndexHigh) << 32) | itemInfo.nFileIndexLow)};
}


struct FsItem
{
    Zstring itemName;
    std::optional<FsItemDetails> details; //no value: call getItemDetails()
};

/*  one call per buffer instead of one per item: names, sizes, times and file IDs come together
    - FileIdBothDirectoryInfo: not supported by all network drives => FindFirstFileEx() (zen/file_traverser.h) has the same data, but no file IDs
    - NTFS updates size and time in the folder only when a file is closed, and of a file with several hard links only for the name
      that was used for the change: accepted, as by Explorer (and by FreeFileSync on Windows)                                           */
std::vector<FsItem> getDirContentFlat(const Zstring& dirPath) //throw FileError
{
    const HANDLE hDir = ::CreateFileW(toWinApiPath(dirPath).c_str(), //LPCWSTR lpFileName
                                      FILE_LIST_DIRECTORY,           //DWORD dwDesiredAccess
                                      FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, //DWORD dwShareMode
                                      nullptr,                       //LPSECURITY_ATTRIBUTES lpSecurityAttributes
                                      OPEN_EXISTING,                 //DWORD dwCreationDisposition
                                      FILE_FLAG_BACKUP_SEMANTICS,    //DWORD dwFlagsAndAttributes; follows symlinks
                                      nullptr);                      //HANDLE hTemplateFile
    if (hDir == INVALID_HANDLE_VALUE)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot open directory %x."), L"%x", fmtPath(dirPath)), "CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hDir));

    std::vector<FsItem> output;
    std::vector<uint64_t> buf(64 * 1024 / sizeof(uint64_t)); //64 KB: limit of some network drives; FILE_ID_BOTH_DIR_INFO must be 8-byte-aligned

    for (bool firstCall = true;; firstCall = false)
    {
        if (!::GetFileInformationByHandleEx(hDir, firstCall ? FileIdBothDirectoryRestartInfo : FileIdBothDirectoryInfo,
                                            buf.data(), static_cast<DWORD>(buf.size() * sizeof(uint64_t))))
        {
            const DWORD ec = ::GetLastError();
            if (ec == ERROR_NO_MORE_FILES)
                return output;
            if (firstCall)
            {
                if (ec == ERROR_FILE_NOT_FOUND) //empty volume root
                    return output;

                if (ec == ERROR_INVALID_PARAMETER || ec == ERROR_NOT_SUPPORTED || ec == ERROR_INVALID_FUNCTION || ec == ERROR_CALL_NOT_IMPLEMENTED || ec == ERROR_INVALID_LEVEL)
                {
                    traverseFolder(dirPath, //throw FileError
                    [&](const FileInfo&    fi) { output.push_back({fi.itemName, FsItemDetails{ItemType::file,    fi.modTime, fi.fileSize, 0 /*filePrint*/}}); },
                    [&](const FolderInfo&  fi) { output.push_back({fi.itemName, FsItemDetails{ItemType::folder,  0, 0, 0}}); },
                    [&](const SymlinkInfo& si) { output.push_back({si.itemName, FsItemDetails{ItemType::symlink, si.modTime, 0, 0}}); });
                    return output;
                }
            }
            throw FileError(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("GetFileInformationByHandleEx(FileIdBothDirectoryInfo)", ec));
        }

        const std::byte* const bufStart = reinterpret_cast<const std::byte*>(buf.data());
        for (size_t pos = 0;;)
        {
            const auto& itemInfo = *static_cast<const FILE_ID_BOTH_DIR_INFO*>(static_cast<const void*>(bufStart + pos));
            const std::wstring_view itemNameRaw(itemInfo.FileName, itemInfo.FileNameLength / sizeof(wchar_t)); //not null-terminated

            if (itemNameRaw != L"." && itemNameRaw != L"..")
            {
                FsItem item{utfTo<Zstring>(itemNameRaw), std::nullopt};
                if (item.itemName.empty()) //show error instead of endless recursion!!!
                    throw FileError(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("GetFileInformationByHandleEx", L"", L"Folder contains an item without name."));

                if (!(itemInfo.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT)) //else: may be a symlink or junction
                {
                    const bool isFolder = itemInfo.FileAttributes & FILE_ATTRIBUTE_DIRECTORY;
                    const FILETIME modTime = {.dwLowDateTime = itemInfo.LastWriteTime.LowPart, .dwHighDateTime = static_cast<DWORD>(itemInfo.LastWriteTime.HighPart)};
                    const uint64_t fileId = makeUnsigned(itemInfo.FileId.QuadPart);
                    item.details = FsItemDetails{isFolder ? ItemType::folder : ItemType::file,
                                                 nativeFileTimeToTimeT(modTime),
                                                 makeUnsigned(itemInfo.EndOfFile.QuadPart),
                                                 isFolder || fileId == static_cast<uint64_t>(-1) /*ReFS: doesn't fit into 64 bit*/ ? 0 : getFileFingerprint(fileId)};
                }
                output.push_back(std::move(item));
            }

            if (itemInfo.NextEntryOffset == 0)
                break;
            pos += itemInfo.NextEntryOffset;
        }
    }
}
#endif


FsItemDetails getItemDetails(const Zstring& itemPath) //throw FileError
{
#if defined ZEN_WIN
    try
    {
        return getItemDetailsImpl(itemPath, false /*followSymlink*/); //throw SysError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(itemPath)), e.toString()); }
#else
    struct stat itemInfo = {};
    if (::lstat(itemPath.c_str(), &itemInfo) != 0) //lstat() does not resolve symlinks
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(itemPath)), "lstat");

    return {S_ISLNK(itemInfo.st_mode) ? ItemType::symlink : //on Linux there is no distinction between file and directory symlinks!
            (S_ISDIR(itemInfo.st_mode) ? ItemType::folder : ItemType::file), //a file or named pipe, etc. S_ISREG, S_ISCHR, S_ISBLK, S_ISFIFO, S_ISSOCK
            //=> dont't check using S_ISREG(): see comment in file_traverser.cpp
            itemInfo.st_mtime,
            makeUnsigned(itemInfo.st_size),
            getFileFingerprint(itemInfo.st_ino)};
#endif
}


FsItemDetails getSymlinkTargetDetails(const Zstring& linkPath) //throw FileError
{
    try
    {
#if defined ZEN_WIN
        return getItemDetailsImpl(linkPath, true /*followSymlink*/); //throw SysError
#else
        struct stat itemInfo = {};
        if (::stat(linkPath.c_str(), &itemInfo) != 0)
            THROW_LAST_SYS_ERROR("stat");

        const ItemType targetType = S_ISDIR(itemInfo.st_mode) ? ItemType::folder : ItemType::file;

        const AFS::FingerPrint filePrint = targetType == ItemType::folder ? 0 : getFileFingerprint(itemInfo.st_ino);
        return {targetType,
                itemInfo.st_mtime,
                makeUnsigned(itemInfo.st_size),
                filePrint};
#endif
    }
    catch (const SysError& e)
    {
        throw FileError(replaceCpy(_("Cannot resolve symbolic link %x."), L"%x", fmtPath(linkPath)), e.toString());
    }
}


class SingleFolderTraverser
{
public:
    SingleFolderTraverser(const std::vector<std::pair<Zstring, std::shared_ptr<AFS::TraverserCallback>>>& workload /*throw X*/)
    {
        for (const auto& [folderPath, cb] : workload)
            workload_.push_back({folderPath, cb});

        while (!workload_.empty())
        {
            WorkItem wi = std::move(workload_.    back()); //yes, no strong exception guarantee (std::bad_alloc)
            /**/                    workload_.pop_back();  //

            tryReportingDirError([&] //throw X
            {
                traverseWithException(wi.dirPath, *wi.cb); //throw FileError, X
            }, *wi.cb);
        }
    }

private:
    SingleFolderTraverser           (const SingleFolderTraverser&) = delete;
    SingleFolderTraverser& operator=(const SingleFolderTraverser&) = delete;

    void traverseWithException(const Zstring& dirPath, AFS::TraverserCallback& cb) //throw FileError, X
    {
#if defined ZEN_WIN
        for (const auto& [itemName, bufferedDetails] : getDirContentFlat(dirPath)) //throw FileError
#else
        for (const auto& [itemName] : getDirContentFlat(dirPath)) //throw FileError
#endif
        {
            const Zstring itemPath = appendPath(dirPath, itemName);

            FsItemDetails itemDetails = {};
#if defined ZEN_WIN
            if (bufferedDetails)
                itemDetails = *bufferedDetails;
            else
#endif
            if (!tryReportingItemError([&] //throw X
            {
                itemDetails = getItemDetails(itemPath); //throw FileError
            }, cb, itemName))
                continue; //ignore error: skip file

            switch (itemDetails.type)
            {
                case ItemType::file:
                    cb.onFile({itemName, itemDetails.fileSize, itemDetails.modTime, itemDetails.filePrint, false /*isFollowedSymlink*/}); //throw X
                    break;

                case ItemType::folder:
                    if (std::shared_ptr<AFS::TraverserCallback> cbSub = cb.onFolder({itemName, false /*isFollowedSymlink*/})) //throw X
                        workload_.push_back({itemPath, std::move(cbSub)});
                    break;

                case ItemType::symlink:
                    switch (cb.onSymlink({itemName, itemDetails.modTime})) //throw X
                    {
                        case AFS::TraverserCallback::HandleLink::follow:
                        {
                            FsItemDetails targetDetails = {};
                            if (!tryReportingItemError([&] //throw X
                            {
                                targetDetails = getSymlinkTargetDetails(itemPath); //throw FileError
                            }, cb, itemName))
                                continue;

                            if (targetDetails.type == ItemType::folder)
                            {
                                if (std::shared_ptr<AFS::TraverserCallback> cbSub = cb.onFolder({itemName, true /*isFollowedSymlink*/})) //throw X
                                    workload_.push_back({itemPath, std::move(cbSub)}); //symlink may link to different volume!
                            }
                            else //a file or named pipe, etc.
                                cb.onFile({itemName, targetDetails.fileSize, targetDetails.modTime, targetDetails.filePrint, true /*isFollowedSymlink*/}); //throw X
                        }
                        break;

                        case AFS::TraverserCallback::HandleLink::skip:
                            break;
                    }
                    break;
            }
        }
    }

    struct WorkItem
    {
        Zstring dirPath;
        std::shared_ptr<AFS::TraverserCallback> cb;
    };
    std::vector<WorkItem> workload_;
};


void traverseFolderRecursiveNative(const std::vector<std::pair<Zstring, std::shared_ptr<AFS::TraverserCallback>>>& workload /*throw X*/, size_t) //throw X
{
    SingleFolderTraverser dummy(workload); //throw X
}
//====================================================================================================
//====================================================================================================

class RecycleSessionNative : public AFS::RecycleSession
{
public:
    explicit RecycleSessionNative(const Zstring& baseFolderPath) : baseFolderPath_(baseFolderPath) {}
    //constructor will be running on main thread => keep trivial and defer work to getRecyclerTempPath()!

    void moveToRecycleBin(const AbstractPath& itemPath, const Zstring& logicalRelPath) override; //throw FileError, RecycleBinUnavailable
    void tryCleanup(const std::function<void(const std::wstring& displayPath)>& notifyDeletionStatus /*throw X*/) override; //throw FileError, X

private:
    const Zstring baseFolderPath_;
};

//===========================================================================================================================

struct InputStreamNative : public AFS::InputStream
{
    explicit InputStreamNative(const Zstring& filePath) : fileIn_(filePath) {} //throw FileError, ErrorFileLocked

    size_t getBlockSize() override { return fileIn_.getBlockSize(); } //throw FileError; non-zero block size is AFS contract!

    //may return short; only 0 means EOF! CONTRACT: bytesToRead > 0!
    size_t tryRead(void* buffer, size_t bytesToRead, const IoCallback& notifyUnbufferedIO /*throw X*/) override //throw FileError, ErrorFileLocked, X
    {
        const size_t bytesRead = fileIn_.tryRead(buffer, bytesToRead); //throw FileError, ErrorFileLocked
        if (notifyUnbufferedIO) notifyUnbufferedIO(bytesRead); //throw X
        return bytesRead;
    }

    std::optional<AFS::StreamAttributes> tryGetAttributesFast() override //throw FileError
    {
        const NativeFileInfo& fileInfo = getNativeFileInfo(fileIn_); //throw FileError

        return AFS::StreamAttributes({nativeFileTimeToTimeT(fileInfo.modTime),
                                      fileInfo.fileSize,
                                      fileInfo.filePrint});
    }

private:
    FileInputPlain fileIn_;
};

//===========================================================================================================================

struct OutputStreamNative : public AFS::OutputStreamImpl
{
    OutputStreamNative(const Zstring& filePath,
                       std::optional<uint64_t> streamSize,
                       std::optional<time_t> modTime) :
        fileOut_(filePath), //throw FileError, ErrorTargetExisting
        modTime_(modTime)
    {
        if (streamSize) //preallocate disk space + reduce fragmentation
            fileOut_.reserveSpace(*streamSize); //throw FileError
    }

    size_t getBlockSize() override { return fileOut_.getBlockSize(); } //throw FileError

    size_t tryWrite(const void* buffer, size_t bytesToWrite, const IoCallback& notifyUnbufferedIO /*throw X*/) override //throw FileError, X; may return short! CONTRACT: bytesToWrite > 0
    {
        const size_t bytesWritten = fileOut_.tryWrite(buffer, bytesToWrite); //throw FileError
        if (notifyUnbufferedIO) notifyUnbufferedIO(bytesWritten); //throw X
        return bytesWritten;
    }

    AFS::FinalizeResult finalize(const IoCallback& notifyUnbufferedIO /*throw X*/) override //throw FileError, X
    {
        AFS::FinalizeResult result;

        result.filePrint = getNativeFileInfo(fileOut_).filePrint; //throw FileError

        fileOut_.close(); //throw FileError
        //output finalized => no more exceptions from here on!
        //--------------------------------------------------------------------

        /* is setting modtime after closing the file handle a pessimization?
           no, needed for functional correctness, see file_access.cpp::copyNewFile() for macOS/Linux
           even required on Windows: https://freefilesync.org/forum/viewtopic.php?t=10781 */
        try
        {
            if (modTime_)
                setFileTime(fileOut_.getFilePath(), *modTime_, ProcSymlink::follow); //throw FileError
        }
        catch (const FileError& e) { result.errorModTime = e; /*might slice derived class?*/ }

        return result;
    }

private:
    FileOutputPlain fileOut_;
    const std::optional<time_t> modTime_;
};

//===========================================================================================================================

class NativeFileSystem : public AbstractFileSystem
{
public:
    explicit NativeFileSystem(const Zstring& rootPath) : rootPath_(rootPath) {}

#if defined ZEN_WIN
    /*  the path for every access: "file:x", a valid name on a server or in a ZIP archive, is the alternate data stream "x" of "file", and
        "file::$DATA" the file itself => creating, overwriting or deleting such an item would hit another one! (other invalid characters just fail)
        no drive letter in AfsPath: relative to the root folder                                                                             */
    Zstring getNativePath(const AfsPath& itemPath) const //throw FileError
    {
        if (startsWith(rootPath_, Zstr("?:"))) //zen/resolve_path.cpp
            throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(getNativePathUnchecked(itemPath))),
                            getUnresolvedPathError(itemPath.value)); //no volume with this name, two of them, unknown macro

        if (contains(itemPath.value, Zstr(':')))
            throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(getNativePathUnchecked(itemPath))),
                            L"The character \":\" is not allowed in item names on Windows.");
        return getNativePathUnchecked(itemPath);
    }

    Zstring getNativePathUnchecked(const AfsPath& itemPath) const { return isNullFileSystem() ? Zstring{} : appendPath(rootPath_, itemPath.value); } //for display only
#else
    Zstring getNativePath(const AfsPath& itemPath) const { return isNullFileSystem() ? Zstring{} : appendPath(rootPath_, itemPath.value); }
    Zstring getNativePathUnchecked(const AfsPath& itemPath) const { return getNativePath(itemPath); }
#endif

private:
    Zstring getInitPathPhrase(const AfsPath& itemPath) const override { return makePathPhrase(getNativePathUnchecked(itemPath)); }

    std::vector<Zstring> getPathPhraseAliases(const AfsPath& itemPath) const override
    {
        if (isNullFileSystem())
            return {};

        return ::getPathPhraseAliases(getNativePathUnchecked(itemPath));
    }

    std::wstring getDisplayPath(const AfsPath& itemPath) const override { return utfTo<std::wstring>(getNativePathUnchecked(itemPath)); }

    bool isNullFileSystem() const override { return rootPath_.empty(); }

    std::weak_ordering compareDeviceSameAfsType(const AbstractFileSystem& afsRhs) const override
    {
        return compareNativePath(rootPath_, static_cast<const NativeFileSystem&>(afsRhs).rootPath_);
    }

    //----------------------------------------------------------------------------------------------------------------
    static ItemType zenToAfsItemType(zen::ItemType type)
    {
        switch (type)
        {
            case zen::ItemType::file:
                return AFS::ItemType::file;
            case zen::ItemType::folder:
                return AFS::ItemType::folder;
            case zen::ItemType::symlink:
                return AFS::ItemType::symlink;
        }
        assert(false);
        return static_cast<AFS::ItemType>(type);
    }

    ItemType getItemType(const AfsPath& itemPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        return zenToAfsItemType(zen::getItemType(getNativePath(itemPath))); //throw FileError
    }

    std::optional<ItemType> getItemTypeIfExists(const AfsPath& itemPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        if (const std::optional<zen::ItemType> type = zen::getItemTypeIfExists(getNativePath(itemPath))) //throw FileError
            return zenToAfsItemType(*type);
        return std::nullopt;
    }

    //----------------------------------------------------------------------------------------------------------------
    //already existing: fail
    void createFolderPlain(const AfsPath& folderPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        createDirectory(getNativePath(folderPath)); //throw FileError, ErrorTargetExisting
    }

    void removeFilePlain(const AfsPath& filePath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        zen::removeFilePlain(getNativePath(filePath)); //throw FileError
    }

    void removeSymlinkPlain(const AfsPath& linkPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        zen::removeSymlinkPlain(getNativePath(linkPath)); //throw FileError
    }

    void removeFolderPlain(const AfsPath& folderPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        zen::removeDirectoryPlain(getNativePath(folderPath)); //throw FileError
    }

    void removeFolderIfExistsRecursion(const AfsPath& folderPath, //throw FileError
                                       const std::function<void(const std::wstring& displayPath)>& onBeforeFileDeletion   /*throw X*/,
                                       const std::function<void(const std::wstring& displayPath)>& onBeforeSymlinkDeletion/*throw X*/,
                                       const std::function<void(const std::wstring& displayPath)>& onBeforeFolderDeletion /*throw X*/) const override
    {
        //default implementation: folder traversal
        AFS::removeFolderIfExistsRecursion(folderPath, onBeforeFileDeletion, onBeforeSymlinkDeletion, onBeforeFolderDeletion); //throw FileError, X
    }

    //----------------------------------------------------------------------------------------------------------------
    AbstractPath getSymlinkResolvedPath(const AfsPath& linkPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        const Zstring nativePath = getNativePath(linkPath);

        const Zstring resolvedPath = zen::getSymlinkResolvedPath(nativePath); //throw FileError
        const std::optional<zen::PathComponents> comp = parsePathComponents(resolvedPath);
        if (!comp)
            throw FileError(replaceCpy(_("Cannot determine final path for %x."), L"%x", fmtPath(nativePath)),
                            replaceCpy<std::wstring>(L"Invalid path %x.", L"%x", fmtPath(resolvedPath)));

        return AbstractPath(makeSharedRef<NativeFileSystem>(comp->rootPath), AfsPath(comp->relPath));
    }

    bool equalSymlinkContentForSameAfsType(const AfsPath& linkPathL, const AbstractPath& linkPathR) const override //throw FileError
    {
        initComForThread(); //throw FileError

        const NativeFileSystem& nativeFsR = static_cast<const NativeFileSystem&>(linkPathR.afsDevice.ref());

        const SymlinkRawContent linkContentL = getSymlinkRawContent(getNativePath(linkPathL)); //throw FileError
        const SymlinkRawContent linkContentR = getSymlinkRawContent(nativeFsR.getNativePath(linkPathR.afsPath)); //throw FileError

        if (linkContentL.targetPath != linkContentR.targetPath)
            return false;
#if defined ZEN_WIN
        if (linkContentL.isJunction != linkContentR.isJunction)
            return false;
#endif

        return true;
    }
    //----------------------------------------------------------------------------------------------------------------

    //return value always bound:
    std::unique_ptr<InputStream> getInputStream(const AfsPath& filePath) const override //throw FileError, ErrorFileLocked
    {
        initComForThread(); //throw FileError
        return std::make_unique<InputStreamNative>(getNativePath(filePath)); //throw FileError, ErrorFileLocked
    }

    //already existing: undefined behavior! (e.g. fail/overwrite/auto-rename)
    //=> actual behavior: fail with clear error message
    std::unique_ptr<OutputStreamImpl> getOutputStream(const AfsPath& filePath, //throw FileError
                                                      std::optional<uint64_t> streamSize,
                                                      std::optional<time_t> modTime) const override
    {
        initComForThread(); //throw FileError
        return std::make_unique<OutputStreamNative>(getNativePath(filePath), streamSize, modTime); //throw FileError, ErrorTargetExisting
    }

    //----------------------------------------------------------------------------------------------------------------
    void traverseFolderRecursive(const TraverserWorkload& workload /*throw X*/, size_t parallelOps) const override
    {
        //initComForThread() -> done on traverser worker threads

        std::vector<std::pair<Zstring, std::shared_ptr<TraverserCallback>>> initialWorkItems;
        for (const auto& [folderPath, cb] : workload)
#if defined ZEN_WIN
            tryReportingDirError([&, &folderPath2 = folderPath, &cb2 = cb] { initialWorkItems.emplace_back(getNativePath(folderPath2) /*throw FileError*/, cb2); }, *cb); //throw X
#else
            initialWorkItems.emplace_back(getNativePath(folderPath), cb);
#endif

        traverseFolderRecursiveNative(initialWorkItems, parallelOps); //throw X
    }
    //----------------------------------------------------------------------------------------------------------------

    //symlink handling: follow
    //already existing: undefined behavior! (e.g. fail/overwrite/auto-rename)
    //=> actual behavior: fail with clear error message
    FileCopyResult copyFileForSameAfsType(const AfsPath& sourcePath, const StreamAttributes& sourceAttr, //throw FileError, ErrorFileLocked, X
                                          const AbstractPath& targetPath, bool copyFilePermissions, const IoCallback& notifyUnbufferedIO /*throw X*/) const override
    {
        const Zstring nativePathTarget = static_cast<const NativeFileSystem&>(targetPath.afsDevice.ref()).getNativePath(targetPath.afsPath);

        initComForThread(); //throw FileError

        const zen::FileCopyResult nativeResult = copyNewFile(getNativePath(sourcePath), nativePathTarget, notifyUnbufferedIO); //throw FileError, ErrorTargetExisting, ErrorFileLocked, X

        //at this point we know we created a new file, so it's fine to delete it for cleanup!
        ZEN_ON_SCOPE_FAIL(try { zen::removeFilePlain(nativePathTarget); }
                              catch (const FileError& e) { logExtraError(e.toString()); });

        if (copyFilePermissions)
            copyItemPermissions(getNativePath(sourcePath), nativePathTarget, ProcSymlink::follow); //throw FileError

        FileCopyResult result;
        result.fileSize = nativeResult.fileSize;
        //caveat: modTime will be incorrect for file systems with imprecise file times, e.g. see FAT_FILE_TIME_PRECISION_SEC
        result.modTime = nativeFileTimeToTimeT(nativeResult.sourceModTime);
        result.sourceFilePrint = getFileFingerprint(nativeResult.sourceFileIdx);
        result.targetFilePrint = getFileFingerprint(nativeResult.targetFileIdx);
        result.errorModTime = nativeResult.errorModTime;
        return result;
    }

    //symlink handling: follow
    //already existing: fail
    void copyNewFolderForSameAfsType(const AfsPath& sourcePath, const AbstractPath& targetPath, bool copyFilePermissions) const override //throw FileError
    {
        initComForThread(); //throw FileError

        const Zstring& sourcePathNative = getNativePath(sourcePath);
        const Zstring& targetPathNative = static_cast<const NativeFileSystem&>(targetPath.afsDevice.ref()).getNativePath(targetPath.afsPath);

        zen::createDirectory(targetPathNative); //throw FileError, ErrorTargetExisting

        try
        {
            copyDirectoryAttributes(sourcePathNative, targetPathNative); //throw FileError
        }
        catch (FileError&) {} //[!] too unimportant + too frequent for external devices, e.g. "ERROR_INVALID_PARAMETER [SetFileInformationByHandle(FileBasicInfo)]" on Samba share

        if (copyFilePermissions)
            copyItemPermissions(sourcePathNative, targetPathNative, ProcSymlink::follow); //throw FileError
    }

    //already existing: fail
    void copySymlinkForSameAfsType(const AfsPath& sourcePath, const AbstractPath& targetPath, bool copyFilePermissions) const override //throw FileError
    {
        const Zstring targetPathNative = static_cast<const NativeFileSystem&>(targetPath.afsDevice.ref()).getNativePath(targetPath.afsPath);

        initComForThread(); //throw FileError
        zen::copySymlink(getNativePath(sourcePath), targetPathNative); //throw FileError

        ZEN_ON_SCOPE_FAIL(try { zen::removeSymlinkPlain(targetPathNative); }
                              catch (const FileError& e) { logExtraError(e.toString()); });

        if (copyFilePermissions)
            copyItemPermissions(getNativePath(sourcePath), targetPathNative, ProcSymlink::asLink); //throw FileError
    }

    //already existing: undefined behavior! (e.g. fail/overwrite)
    //=> actual behavior: fail with clear error message
    void moveAndRenameItemForSameAfsType(const AfsPath& pathFrom, const AbstractPath& pathTo) const override //throw FileError, ErrorMoveUnsupported
    {
        //perf test: detecting different volumes by path is ~30 times faster than having ::MoveFileEx() fail with ERROR_NOT_SAME_DEVICE (6µs vs 190µs)
        //=> maybe we can even save some actual I/O in some cases?
        if (compareDeviceSameAfsType(pathTo.afsDevice.ref()) != std::weak_ordering::equivalent)
            throw ErrorMoveUnsupported(generateMoveErrorMsg(pathFrom, pathTo), _("Operation not supported between different devices."));

        initComForThread(); //throw FileError
        const Zstring nativePathTarget = static_cast<const NativeFileSystem&>(pathTo.afsDevice.ref()).getNativePath(pathTo.afsPath);

        zen::moveAndRenameItem(getNativePath(pathFrom), nativePathTarget, false /*replaceExisting*/); //throw FileError, ErrorTargetExisting, ErrorMoveUnsupported
        //may fail with ERROR_ALREADY_EXISTS despite previously existing file already deleted
        //=> reason: corrupted disk, fixable via Windows error checking! https://freefilesync.org/forum/viewtopic.php?t=9776
    }

    bool supportsPermissions(const AfsPath& folderPath) const override //throw FileError
    {
        initComForThread(); //throw FileError
        return zen::supportsPermissions(getNativePath(folderPath));
    }

    //----------------------------------------------------------------------------------------------------------------
    FileIconHolder getFileIcon(const AfsPath& filePath, int pixelSize) const override //throw FileError; (optional return value)
    {
        initComForThread(); //throw FileError
        try
        {
            return fff::getFileIcon(getNativePath(filePath), pixelSize); //throw SysError
        }
        catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file %x."), L"%x", fmtPath(getDisplayPath(filePath))), e.toString()); }
    }

    ImageHolder getThumbnailImage(const AfsPath& filePath, int pixelSize) const override //throw FileError; (optional return value)
    {
        initComForThread(); //throw FileError
        try
        {
            return fff::getThumbnailImage(getNativePath(filePath), pixelSize); //throw SysError
        }
        catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file %x."), L"%x", fmtPath(getDisplayPath(filePath))), e.toString()); }
    }

    void authenticateAccess(const RequestPasswordFun& requestPassword /*throw X*/) const override //throw FileError, (X)
    {
    }

    bool hasNativeTransactionalCopy() const override { return false; }
    //----------------------------------------------------------------------------------------------------------------

    int64_t getFreeDiskSpace(const AfsPath& folderPath) const override //throw FileError, returns < 0 if not available
    {
        initComForThread(); //throw FileError
        return zen::getFreeDiskSpace(getNativePath(folderPath)); //throw FileError
    }

    std::unique_ptr<RecycleSession> createRecyclerSession(const AfsPath& folderPath) const override //throw FileError, (RecycleBinUnavailable)
    {
        initComForThread(); //throw FileError
        return std::make_unique<RecycleSessionNative>(getNativePath(folderPath));
    }

    //fails if item is not existing
    void moveToRecycleBin(const AfsPath& itemPath) const override //throw FileError, RecycleBinUnavailable
    {
        initComForThread(); //throw FileError
        zen::moveToRecycleBin(getNativePath(itemPath)); //throw FileError, RecycleBinUnavailable
    }

    const Zstring rootPath_;
};

//===========================================================================================================================



//- fails if item is not existing
//- multi-threaded access: internally synchronized!
void RecycleSessionNative::moveToRecycleBin(const AbstractPath& itemPath, const Zstring& logicalRelPath) //throw FileError, RecycleBinUnavailable
{
    const Zstring& itemPathNative = getNativeItemPath(itemPath);
    if (itemPathNative.empty())
        throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");

#if defined ZEN_WIN
    static_cast<const NativeFileSystem&>(itemPath.afsDevice.ref()).getNativePath(itemPath.afsPath); //throw FileError: check the item name
#endif
    zen::moveToRecycleBin(itemPathNative); //throw FileError, RecycleBinUnavailable
}


void RecycleSessionNative::tryCleanup(const std::function<void(const std::wstring& displayPath)>& notifyDeletionStatus /*throw X*/) //throw FileError, X
{
}
}


//coordinate changes with getResolvedFilePath()!
bool fff::acceptsItemPathPhraseNative(const Zstring& itemPathPhrase) //noexcept
{
    Zstring path = expandMacros(itemPathPhrase); //expand before trimming!
    trim(path);

    if (path.empty()) //eat up empty paths before other AFS implementations get a chance!
        return true;


    if (startsWith(path, Zstr('['))) //drive letter by volume name syntax
        return true;

    //don't accept relative paths!!! indistinguishable from MTP paths as shown in Explorer's address bar!
    return static_cast<bool>(parsePathComponents(path));
}


AbstractPath fff::createItemPathNative(const Zstring& itemPathPhrase) //noexcept
{
    const Zstring& itemPath = getResolvedFilePath(itemPathPhrase);
    return createItemPathNativeNoFormatting(itemPath);
}


AbstractPath fff::createItemPathNativeNoFormatting(const Zstring& nativePath) //noexcept
{
    if (const std::optional<PathComponents> pc = parsePathComponents(nativePath))
        return AbstractPath(makeSharedRef<NativeFileSystem>(pc->rootPath), AfsPath(pc->relPath));

    assert(nativePath.empty()); //broken path syntax
    return AbstractPath(makeSharedRef<NativeFileSystem>(nativePath), AfsPath());
}


Zstring fff::getNativeItemPath(const AbstractPath& itemPath)
{
    if (const auto nativeDevice = dynamic_cast<const NativeFileSystem*>(&itemPath.afsDevice.ref()))
        return nativeDevice->getNativePathUnchecked(itemPath.afsPath);
    return {};
}
