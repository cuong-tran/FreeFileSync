// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "file_access.h"
#include <algorithm>
#include <variant>
#include "file_traverser.h"
#include "scope_guard.h"
#include "symlink_target.h"
#include "file_io.h"
#include "crc.h"
#include "guid.h"
#include "ring_buffer.h"

#include "build_info.h"
#if defined ZEN_LINUX
    #include <sys/vfs.h> //statfs
    #ifdef HAVE_SELINUX
        #include <selinux/selinux.h>
    #endif
#elif defined ZEN_MAC
    #include <sys/mount.h> //statfs
    #include <copyfile.h>  //fcopyfile: extended attributes
    #include <sys/acl.h>
    #include <sys/attr.h> //getattrlist: volume capabilities
    #include <map>
#endif

#if defined ZEN_WIN
    #include "win.h"
    #include <winioctl.h> //FSCTL_SET_REPARSE_POINT
#else

    #include <fcntl.h> //open, close, AT_SYMLINK_NOFOLLOW, UTIME_OMIT
    #include <sys/stat.h>
    #include <zen/stream_buffer.h>
#endif

#if defined ZEN_MAC && !defined st_mtim
    #define st_mtim st_mtimespec //macOS names the nanosecond time stamps of struct stat st_*timespec
#endif

using namespace zen;


namespace
{


struct SysErrorCode : public zen::SysError
{
    SysErrorCode(const std::string& functionName, ErrorCode ec) : SysError(formatSystemError(functionName, ec)), errorCode(ec) {}

    const ErrorCode errorCode;
};


#if defined ZEN_WIN
//the attributes Windows items carry from source to target, like the mode bits on Linux and macOS: read-only, hidden, system,
//archive, not content indexed (compression, encryption, sparse and the like are properties of how a volume stores the data)
constexpr DWORD copiedFileAttributes = FILE_ATTRIBUTE_READONLY | FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM |
                                       FILE_ATTRIBUTE_ARCHIVE | FILE_ATTRIBUTE_NOT_CONTENT_INDEXED;

DWORD getFileAttributesPlain(const Zstring& itemPath) //throw SysErrorCode; does not follow links
{
    const DWORD attr = ::GetFileAttributesW(toWinApiPath(itemPath).c_str());
    if (attr == INVALID_FILE_ATTRIBUTES)
        throw SysErrorCode("GetFileAttributes", ::GetLastError());
    return attr;
}


//links are reparse points of two kinds: symlinks (to files or folders) and junctions (NTFS mount points, to folders); other
//reparse points (OneDrive and other cloud files, deduplicated files, AppExecLinks) hold data of their own: files and folders
bool isLinkReparseTag(DWORD reparseTag) { return reparseTag == IO_REPARSE_TAG_SYMLINK || reparseTag == IO_REPARSE_TAG_MOUNT_POINT; }

DWORD getReparseTag(const Zstring& itemPath) //throw SysErrorCode
{
    WIN32_FIND_DATAW findData = {};
    const HANDLE hFind = ::FindFirstFileExW(toWinApiPath(itemPath).c_str(), FindExInfoBasic, &findData, FindExSearchNameMatch, nullptr, 0);
    if (hFind == INVALID_HANDLE_VALUE)
        throw SysErrorCode("FindFirstFileEx", ::GetLastError());
    ::FindClose(hFind);
    return (findData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) ? findData.dwReserved0 : 0; //dwReserved0: the reparse tag
}


ItemType getItemTypeImpl(const Zstring& itemPath) //throw SysErrorCode
{
    const DWORD attr = getFileAttributesPlain(itemPath); //throw SysErrorCode
    if ((attr & FILE_ATTRIBUTE_REPARSE_POINT) && getParentFolderPath(itemPath)) //FindFirstFileEx() can't look at volume roots
        if (isLinkReparseTag(getReparseTag(itemPath))) //throw SysErrorCode
            return ItemType::symlink;
    if (attr & FILE_ATTRIBUTE_DIRECTORY)
        return ItemType::folder;
    return ItemType::file;
}
#else
ItemType getItemTypeImpl(const Zstring& itemPath) //throw SysErrorCode
{
    struct stat itemInfo = {};
    if (::lstat(itemPath.c_str(), &itemInfo) != 0)
        throw SysErrorCode("lstat", errno);

    if (S_ISLNK(itemInfo.st_mode))
        return ItemType::symlink;
    if (S_ISDIR(itemInfo.st_mode))
        return ItemType::folder;
    return ItemType::file; //S_ISREG || S_ISCHR || S_ISBLK || S_ISFIFO || S_ISSOCK
}
#endif


std::variant<ItemType, Zstring /*last existing parent path*/> getItemTypeIfExistsImpl(const Zstring& itemPath) //throw SysError
{
    try
    {
        //fast check: 1. perf 2. expected by getFolderStatusNonBlocking()
        return getItemTypeImpl(itemPath); //throw SysErrorCode
    }
    catch (const SysErrorCode& e) //let's dig deeper, but *only* if error code sounds like "not existing"
    {
        const std::optional<Zstring>& parentPath = getParentFolderPath(itemPath);
        if (!parentPath) //device root => quick access test
            throw;
#if defined ZEN_WIN
        if (e.errorCode == ERROR_FILE_NOT_FOUND || e.errorCode == ERROR_PATH_NOT_FOUND)
#else
        if (e.errorCode == ENOENT)
#endif
        {
            const std::variant<ItemType, Zstring /*last existing parent path*/> parentTypeOrPath = getItemTypeIfExistsImpl(*parentPath); //throw SysError

            if (const ItemType* parentType = std::get_if<ItemType>(&parentTypeOrPath))
            {
                if (*parentType == ItemType::file /*obscure, but possible*/)
                    throw SysError(replaceCpy(_("The name %x is already used by another item."), L"%x", fmtPath(getItemName(*parentPath))));

                const Zstring itemName = getItemName(itemPath);
                assert(!itemName.empty());

                try
                {
                    traverseFolder(*parentPath, //throw FileError
                                   [&](const    FileInfo& fi) { if (fi.itemName == itemName) throw SysError(_("Temporary access error:") + L' ' + e.toString()); },
                                   [&](const  FolderInfo& fi) { if (fi.itemName == itemName) throw SysError(_("Temporary access error:") + L' ' + e.toString()); },
                                   [&](const SymlinkInfo& si) { if (si.itemName == itemName) throw SysError(_("Temporary access error:") + L' ' + e.toString()); });
                    //- case-sensitive comparison! itemPath must be normalized!
                    //- finding the item after getItemType() previously failed is exceptional
                }
                catch (const FileError& e2) { throw SysError(replaceCpy(e2.toString(), L"\n\n", L'\n')); }

                return *parentPath;
            }
            else
                return parentTypeOrPath;
        }
        else
            throw;
    }
}
}


ItemType zen::getItemType(const Zstring& itemPath) //throw FileError
{
    try
    {
        return getItemTypeImpl(itemPath); //throw SysErrorCode
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}


std::optional<ItemType> zen::getItemTypeIfExists(const Zstring& itemPath) //throw FileError
{
    try
    {
        const std::variant<ItemType, Zstring /*last existing parent path*/> typeOrPath = getItemTypeIfExistsImpl(itemPath); //throw SysError
        if (const ItemType* type = std::get_if<ItemType>(&typeOrPath))
            return *type;
        else
            return std::nullopt;
    }
    catch (const SysError& e)
    {
        throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(itemPath)), e.toString());
    }
}


namespace
{
}


//- symlink handling: follow
//- returns < 0 if not available
//- folderPath does not need to exist (yet)
int64_t zen::getFreeDiskSpace(const Zstring& folderPath) //throw FileError
{
    try
    {
        const Zstring existingPath = [&]
        {
            const std::variant<ItemType, Zstring /*last existing parent path*/> typeOrPath = getItemTypeIfExistsImpl(folderPath); //throw SysError
            if (std::get_if<ItemType>(&typeOrPath))
                return folderPath;
            else
                return std::get<Zstring>(typeOrPath);
        }();
#if defined ZEN_WIN
        ULARGE_INTEGER bytesFree = {}; //free space available to this user (quotas)
        if (!::GetDiskFreeSpaceExW(toWinApiPath(appendSeparator(existingPath)).c_str(), &bytesFree, nullptr, nullptr)) //follows links
            THROW_LAST_SYS_ERROR("GetDiskFreeSpaceEx");
        return bytesFree.QuadPart > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) ? -1 : static_cast<int64_t>(bytesFree.QuadPart);
#else
        struct statfs info = {};
        if (::statfs(existingPath.c_str(), &info) != 0) //follows symlinks!
            THROW_LAST_SYS_ERROR("statfs");
        //Linux: "Fields that are undefined for a particular file system are set to 0."
        //macOS: "Fields that are undefined for a particular file system are set to -1." - mkay :>
        if (makeSigned(info.f_bsize)  <= 0 ||
            makeSigned(info.f_bavail) <= 0)
            return -1;

        return static_cast<int64_t>(info.f_bsize) * info.f_bavail;
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot determine free disk space for %x."), L"%x", fmtPath(folderPath)), e.toString()); }
}


uint64_t zen::getFileSize(const Zstring& filePath) //throw FileError
{
    try
    {
#if defined ZEN_WIN
        //follows links like stat(): the size of the file a link points to
        const HANDLE hFile = ::CreateFileW(toWinApiPath(filePath).c_str(), 0 /*attributes only*/, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
            THROW_LAST_SYS_ERROR("CreateFile");
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hFile));

        LARGE_INTEGER fileSize = {};
        if (!::GetFileSizeEx(hFile, &fileSize))
            THROW_LAST_SYS_ERROR("GetFileSizeEx");
        return static_cast<uint64_t>(fileSize.QuadPart);
#else
        struct stat fileInfo = {};
        if (::stat(filePath.c_str(), &fileInfo) != 0)
            THROW_LAST_SYS_ERROR("stat");

        return fileInfo.st_size;
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(filePath)), e.toString()); }
}


Zstring zen::getTempFolderPath() //throw FileError
{
#if defined ZEN_WIN
    //GetTempPath2W() (Windows 11 and 10 21H2+) gives SYSTEM processes their own folder; GetTempPathW() everywhere else: TMP, TEMP or USERPROFILE
    std::wstring buf(MAX_PATH + 1, L'\0');
    const DWORD charsWritten = ::GetTempPathW(static_cast<DWORD>(buf.size()), buf.data()); //"maximum possible return value is MAX_PATH+1"
    if (charsWritten == 0 || charsWritten >= buf.size())
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read file attributes of %x."), L"%x", L"%TEMP%"), "GetTempPath");
    Zstring tempPath = fromWinApiPath(std::wstring_view(buf.data(), charsWritten)); //with trailing backslash
    if (endsWith(tempPath, FILE_NAME_SEPARATOR) && getParentFolderPath(tempPath)) //like TMPDIR and P_tmpdir: no separator, except for a root
        tempPath.pop_back();
    return tempPath;
#else
    if (const std::optional<Zstring> tempDirPath = getEnvironmentVar("TMPDIR"))
        return *tempDirPath;
    //TMPDIR not set on CentOS 7, WTF!
    return P_tmpdir; //usually resolves to "/tmp"
#endif
}



namespace
{
}


#if defined ZEN_WIN
namespace
{
//unlink() and rmdir() remove read-only items, DeleteFile() and RemoveDirectory() don't: remove the attribute first (as File Explorer
//does after asking); it is put back if the removal fails anyway
void removeItemWin(const Zstring& itemPath, bool isFolder) //throw SysError
{
    const std::wstring itemPathW = toWinApiPath(itemPath);
    auto removeItem = [&] { return isFolder ? ::RemoveDirectoryW(itemPathW.c_str()) : ::DeleteFileW(itemPathW.c_str()); };
    if (removeItem())
        return;

    const DWORD ec = ::GetLastError();
    if (ec == ERROR_ACCESS_DENIED)
        if (const DWORD attr = ::GetFileAttributesW(itemPathW.c_str());
            attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_READONLY))
            if (::SetFileAttributesW(itemPathW.c_str(), attr & ~FILE_ATTRIBUTE_READONLY))
            {
                if (removeItem())
                    return;
                const DWORD ec2 = ::GetLastError();
                ::SetFileAttributesW(itemPathW.c_str(), attr);
                throw SysError(formatSystemError(isFolder ? "RemoveDirectory" : "DeleteFile", ec2));
            }
    throw SysError(formatSystemError(isFolder ? "RemoveDirectory" : "DeleteFile", ec));
}
}
#endif


void zen::removeFilePlain(const Zstring& filePath) //throw FileError
{
    try
    {
#if defined ZEN_WIN
        removeItemWin(filePath, false /*isFolder*/); //throw SysError
#else
        if (::unlink(filePath.c_str()) != 0)
            THROW_LAST_SYS_ERROR("unlink");
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot delete file %x."), L"%x", fmtPath(filePath)), e.toString()); }
}



void zen::removeDirectoryPlain(const Zstring& dirPath) //throw FileError
{
    try
    {
#if defined ZEN_WIN
        removeItemWin(dirPath, true /*isFolder*/); //throw SysError
#else
        if (::rmdir(dirPath.c_str()) != 0)
            THROW_LAST_SYS_ERROR("rmdir");
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot delete directory %x."), L"%x", fmtPath(dirPath)), e.toString()); }
}


void zen::removeSymlinkPlain(const Zstring& linkPath) //throw FileError
{
    try
    {
#if defined ZEN_WIN
        //a link to a folder and a junction are folders themselves (FILE_ATTRIBUTE_DIRECTORY): RemoveDirectory() removes the link only
        removeItemWin(linkPath, (getFileAttributesPlain(linkPath) & FILE_ATTRIBUTE_DIRECTORY) != 0); //throw SysError
#else
        if (::unlink(linkPath.c_str()) != 0)
            THROW_LAST_SYS_ERROR("unlink");
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot delete symbolic link %x."), L"%x", fmtPath(linkPath)), e.toString()); }
}


namespace
{
void removeDirectoryImpl(const Zstring& folderPath) //throw FileError
{
    std::vector<Zstring> folderPaths;
    {
        std::vector<Zstring> filePaths;
        std::vector<Zstring> symlinkPaths;

        //get all files and directories from current directory (WITHOUT subdirectories!)
        traverseFolder(folderPath,
                       [&](const    FileInfo& fi) {    filePaths.push_back(fi.fullPath); },
                       [&](const  FolderInfo& fi) {  folderPaths.push_back(fi.fullPath); },
                       [&](const SymlinkInfo& si) { symlinkPaths.push_back(si.fullPath); }); //throw FileError

        for (const Zstring& filePath : filePaths)
            removeFilePlain(filePath); //throw FileError

        for (const Zstring& symlinkPath : symlinkPaths)
            removeSymlinkPlain(symlinkPath); //throw FileError
    } //=> save stack space and allow deletion of extremely deep hierarchies!

    //delete directories recursively
    for (const Zstring& subFolderPath : folderPaths)
        removeDirectoryImpl(subFolderPath); //throw FileError; call recursively to correctly handle symbolic links

    removeDirectoryPlain(folderPath); //throw FileError
}
}


void zen::removeDirectoryPlainRecursion(const Zstring& dirPath) //throw FileError
{
    try
    {
        if (getItemTypeImpl(dirPath) == ItemType::symlink) //throw SysErrorCode
            removeSymlinkPlain(dirPath); //throw FileError
        else
            removeDirectoryImpl(dirPath); //throw FileError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot delete directory %x."), L"%x", fmtPath(dirPath)), e.toString()); }
}


namespace
{
std::wstring generateMoveErrorMsg(const Zstring& pathFrom, const Zstring& pathTo)
{
    if (getParentFolderPath(pathFrom) == getParentFolderPath(pathTo)) //pure "rename"
        return replaceCpy(replaceCpy(_("Cannot rename %x to %y."),
                                     L"%x", fmtPath(pathFrom)),
                          L"%y", fmtPath(getItemName(pathTo)));
    else //"move" or "move + rename"
        return trimCpy(replaceCpy(replaceCpy(_("Cannot move %x to %y."),
                                             L"%x", L'\n' + fmtPath(pathFrom)),
                                  L"%y", L'\n' + fmtPath(pathTo)));
}

/* Usage overview: (avoid circular pattern!)

  moveAndRenameItem() --> moveAndRenameFileSub()
      |                            /|\
     \|/                            |
             Fix8Dot3NameClash()                */

//wrapper for file system rename function:
void moveAndRenameFileSub(const Zstring& pathFrom, const Zstring& pathTo, bool replaceExisting) //throw FileError, ErrorMoveUnsupported, ErrorTargetExisting
{
    auto getErrorMsg = [&] { return generateMoveErrorMsg(pathFrom, pathTo); };

#if defined ZEN_WIN
    /*  MoveFileEx() without MOVEFILE_COPY_ALLOWED: renames on the same volume, fails with ERROR_NOT_SAME_DEVICE across volumes;
        without MOVEFILE_REPLACE_EXISTING it fails if the target exists, which makes "don't replace" atomic (unlike rename() above).
        A rename that changes the case of the name only is a rename of the item onto itself, which works either way.   */
    const std::wstring pathFromW = toWinApiPath(pathFrom);
    const std::wstring pathToW   = toWinApiPath(pathTo);
    bool moved = ::MoveFileExW(pathFromW.c_str(), pathToW.c_str(), replaceExisting ? MOVEFILE_REPLACE_EXISTING : 0);

    /*  rename() replaces a read-only target, MoveFileEx() doesn't (ERROR_ACCESS_DENIED): e.g. setFileContent() could not save a
        configuration file the user made read-only. Remove the target's read-only attribute and retry; it is not put back after
        the move: the target is now the source file, with the source's attributes (as with rename()). If the retry fails as
        well, the target keeps its attribute.  */
    if (!moved && replaceExisting && ::GetLastError() == ERROR_ACCESS_DENIED)
        if (const DWORD attrTarget = ::GetFileAttributesW(pathToW.c_str());
            attrTarget != INVALID_FILE_ATTRIBUTES && (attrTarget & FILE_ATTRIBUTE_READONLY) && !(attrTarget & FILE_ATTRIBUTE_DIRECTORY))
            if (::SetFileAttributesW(pathToW.c_str(), attrTarget & ~FILE_ATTRIBUTE_READONLY))
            {
                moved = ::MoveFileExW(pathFromW.c_str(), pathToW.c_str(), MOVEFILE_REPLACE_EXISTING);
                if (!moved)
                {
                    const DWORD ec = ::GetLastError();
                    ::SetFileAttributesW(pathToW.c_str(), attrTarget);
                    ::SetLastError(ec);
                }
            }

    if (!moved)
    {
        const DWORD ec = ::GetLastError(); //copy before making other system calls!
        std::wstring errorDescr = formatSystemError("MoveFileEx", ec);

        if (ec == ERROR_NOT_SAME_DEVICE)
            throw ErrorMoveUnsupported(getErrorMsg(), errorDescr);
        if (ec == ERROR_ALREADY_EXISTS || ec == ERROR_FILE_EXISTS)
            throw ErrorTargetExisting(getErrorMsg(), errorDescr);
        if (ec == ERROR_INVALID_NAME)
            for (const Zchar c : getItemName(pathTo))
                if (contains(fileNameForbiddenChars, c))
                {
                    errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                    break;
                }
        throw FileError(getErrorMsg(), errorDescr);
    }
#else

    //rename() will never fail with EEXIST, but always (atomically) overwrite!
    //=> equivalent to SetFileInformationByHandle() + FILE_RENAME_INFO::ReplaceIfExists or ::MoveFileEx() + MOVEFILE_REPLACE_EXISTING
    //Linux: renameat2() with RENAME_NOREPLACE -> still new, probably buggy
    //macOS: no solution https://developer.apple.com/legacy/library/documentation/Darwin/Reference/ManPages/man2/rename.2.html
    if (!replaceExisting)
    {
        struct stat sourceInfo = {};
        if (::lstat(pathFrom.c_str(), &sourceInfo) != 0)
            throw FileError(getErrorMsg(), formatSystemError("lstat(source)", errno));

        struct stat targetInfo = {};
        if (::lstat(pathTo.c_str(), &targetInfo) != 0)
        {
            if (errno != ENOENT)
                throw FileError(getErrorMsg(), formatSystemError("lstat(target)", errno));
        }
        else
        {
            if (sourceInfo.st_dev != targetInfo.st_dev ||
                sourceInfo.st_ino != targetInfo.st_ino)
                throw ErrorTargetExisting(getErrorMsg(), replaceCpy(_("The name %x is already used by another item."), L"%x", fmtPath(getItemName(pathTo))));
            //else: continue with a rename in case
            //caveat: if we have a hardlink referenced by two different paths, the source one will be unlinked => fine, but not exactly a "rename"...
        }
    }

    if (::rename(pathFrom.c_str(), pathTo.c_str()) != 0)
    {
        const int ec = errno; //copy before making other system calls!
        std::wstring errorDescr = formatSystemError("rename", ec);

        if (ec == EXDEV)
            throw ErrorMoveUnsupported(getErrorMsg(), errorDescr);

        if (ec == EINVAL)
            for (const Zchar c : getItemName(pathTo))
                if (contains(fileNameForbiddenChars, c))
                {
                    errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                    break;
                }

        throw FileError(getErrorMsg(), errorDescr);
    }
#endif
}


}


//rename file: no copying!!!
void zen::moveAndRenameItem(const Zstring& pathFrom, const Zstring& pathTo, bool replaceExisting) //throw FileError, ErrorMoveUnsupported, ErrorTargetExisting
{
    try
    {
        moveAndRenameFileSub(pathFrom, pathTo, replaceExisting); //throw FileError, ErrorMoveUnsupported, ErrorTargetExisting
    }
    catch (ErrorTargetExisting&)
    {
        throw;
    }
}

namespace
{
#if defined ZEN_WIN
void setFileTimeNative(const Zstring& itemPath, const FILETIME& modTime, ProcSymlink procSl) //throw FileError
{
    try
    {
        //FILE_WRITE_ATTRIBUTES: enough to set times, also for read-only files; the access time is left alone
        const HANDLE hItem = ::CreateFileW(toWinApiPath(itemPath).c_str(),
                                           FILE_WRITE_ATTRIBUTES,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr,
                                           OPEN_EXISTING,
                                           FILE_FLAG_BACKUP_SEMANTICS /*folders*/ | (procSl == ProcSymlink::asLink ? FILE_FLAG_OPEN_REPARSE_POINT : 0),
                                           nullptr);
        if (hItem == INVALID_HANDLE_VALUE)
            THROW_LAST_SYS_ERROR("CreateFile");
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

        if (!::SetFileTime(hItem, nullptr /*creation time*/, nullptr /*last access time*/, &modTime))
            THROW_LAST_SYS_ERROR("SetFileTime");
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write modification time of %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}
#else
void setFileTimeNative(const Zstring& itemPath, const timespec& modTime, ProcSymlink procSl) //throw FileError
{
    /* [2013-05-01] sigh, we can't use utimensat() on NTFS volumes on Ubuntu: silent failure!!! what morons are programming this shit???
        => fallback to "retarded-idiot version"! -- DarkByte

        [2015-03-09]
         - cannot reproduce issues with NTFS and utimensat() on Ubuntu
         - utimensat() is supposed to obsolete utime/utimes and is also used by "cp" and "touch"
            => let's give utimensat another chance:
            using open()/futimens() for regular files and utimensat(AT_SYMLINK_NOFOLLOW) for symlinks is consistent with "cp" and "touch"!
        cp:    https://github.com/coreutils/coreutils/blob/master/src/cp.c
            => utimensat: https://github.com/coreutils/gnulib/blob/master/lib/utimensat.c
        touch: https://github.com/coreutils/coreutils/blob/master/src/touch.c
            => fdutimensat: https://github.com/coreutils/gnulib/blob/master/lib/fdutimensat.c                  */
    const timespec newTimes[2]
    {
        {.tv_sec = ::time(nullptr)}, //access time; don't use UTIME_NOW/UTIME_OMIT: more bugs! https://freefilesync.org/forum/viewtopic.php?t=1701#p6893
        modTime,
    };
    //test: modTime == 0 is correctly applied (no NOOP!) test2: same behavior for "utime()"

    //hell knows why files on gvfs-mounted Samba shares fail to open(O_WRONLY) returning EOPNOTSUPP:
    //https://freefilesync.org/forum/viewtopic.php?t=2803 => utimensat() works (but not for gvfs SFTP or CIFS)
    if (::utimensat(AT_FDCWD /*'dirfd' ignored for absolute paths*/, itemPath.c_str(), newTimes, procSl == ProcSymlink::asLink ? AT_SYMLINK_NOFOLLOW : 0) == 0)
        return;
    const ErrorCode ecUtimensat = errno;
    try
    {
        if (procSl == ProcSymlink::asLink)
        {
            if (getItemTypeImpl(itemPath) == ItemType::symlink) //throw SysErrorCode
                throw SysError(formatSystemError("utimensat(AT_SYMLINK_NOFOLLOW)", ecUtimensat)); //use lutimes()? just a wrapper around utimensat()!
            //else: fall back
        }

        //in other cases utimensat() returns EINVAL for CIFS/NTFS drives, but open+futimens works: https://freefilesync.org/forum/viewtopic.php?t=387
        int fdFile = ::open(itemPath.c_str(), O_WRONLY |  O_CLOEXEC);
        if (fdFile == -1)
        {
            //2017-07-04: O_WRONLY | O_APPEND seems to avoid EOPNOTSUPP on gvfs SFTP!
            fdFile = ::open(itemPath.c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
            if (fdFile == -1)
                THROW_LAST_SYS_ERROR("open");
        }
        ZEN_ON_SCOPE_EXIT(::close(fdFile));

        if (::futimens(fdFile, newTimes) != 0)
            THROW_LAST_SYS_ERROR("futimens");

        //need  more fallbacks? e.g. futimes()? careful, bugs! futimes() rounds instead of truncates when falling back on utime()!
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write modification time of %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}
#endif


}


void zen::setFileTime(const Zstring& filePath, time_t modTime, ProcSymlink procSl) //throw FileError
{
    const auto modTimeNative = timetToNativeFileTime(modTime);

    setFileTimeNative(filePath,
                      modTimeNative,
                      procSl); //throw FileError
}


bool zen::supportsPermissions(const Zstring& dirPath) //throw FileError
{
    return true;
}


namespace
{
#ifdef HAVE_SELINUX
//copy SELinux security context
void copySecurityContext(const Zstring& source, const Zstring& target, ProcSymlink procSl) //throw FileError
{
    security_context_t contextSource = nullptr;
    const int rv = procSl == ProcSymlink::follow ?
                   ::getfilecon (source.c_str(), &contextSource) :
                   ::lgetfilecon(source.c_str(), &contextSource);
    if (rv < 0)
    {
        if (errno == ENODATA ||  //no security context (allegedly) is not an error condition on SELinux
            errno == EOPNOTSUPP) //extended attributes are not supported by the filesystem
            return;

        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read security context of %x."), L"%x", fmtPath(source)), "getfilecon");
    }
    ZEN_ON_SCOPE_EXIT(::freecon(contextSource));

    {
        security_context_t contextTarget = nullptr;
        const int rv2 = procSl == ProcSymlink::follow ?
                        ::getfilecon(target.c_str(), &contextTarget) :
                        ::lgetfilecon(target.c_str(), &contextTarget);
        if (rv2 < 0)
        {
            if (errno == EOPNOTSUPP)
                return;
            //else: still try to set security context
        }
        else
        {
            ZEN_ON_SCOPE_EXIT(::freecon(contextTarget));

            if (::strcmp(contextSource, contextTarget) == 0) //nothing to do
                return;
        }
    }

    const int rv3 = procSl == ProcSymlink::follow ?
                    ::setfilecon(target.c_str(), contextSource) :
                    ::lsetfilecon(target.c_str(), contextSource);
    if (rv3 < 0)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write security context of %x."), L"%x", fmtPath(target)), "setfilecon");
}
#endif

#if defined ZEN_MAC
enum class VolumeFeature
{
    nativeXattr, //extended attributes stored by the file system itself (not emulated by AppleDouble "._" files)
    acl,
};
//capabilities of the volume a statfs() result belongs to; looked up once per volume (getattrlist() on the mount point)
std::optional<bool> volumeHas(const struct statfs& volInfo, VolumeFeature feature) //nothrow: nullopt if unknown
{
    struct VolCapBuf
    {
        uint32_t length;
        vol_capabilities_attr_t caps;
    } __attribute__((aligned(4), packed));

    using CacheKey = std::pair<std::string /*mount point*/, uint64_t /*fsid*/>;
    static auto& volCapCache = *new Protected<std::map<CacheKey, std::optional<vol_capabilities_attr_t>>>; //never destroyed: used until exit

    const CacheKey key{volInfo.f_mntonname, (static_cast<uint64_t>(static_cast<uint32_t>(volInfo.f_fsid.val[0])) << 32) | static_cast<uint32_t>(volInfo.f_fsid.val[1])};
    std::optional<vol_capabilities_attr_t> caps;
    const bool cached = volCapCache.access([&](auto& cache)
    {
        if (const auto it = cache.find(key); it != cache.end())
        {
            caps = it->second;
            return true;
        }
        return false;
    });
    if (!cached)
    {
        attrlist attrList{.bitmapcount = ATTR_BIT_MAP_COUNT, .volattr = ATTR_VOL_INFO | ATTR_VOL_CAPABILITIES};
        VolCapBuf buf = {};
        if (::getattrlist(volInfo.f_mntonname, &attrList, &buf, sizeof(buf), 0) == 0)
            caps = buf.caps;
        volCapCache.access([&](auto& cache) { cache.emplace(key, caps); });
    }
    const uint32_t bit = feature == VolumeFeature::nativeXattr ? VOL_CAP_INT_EXTENDED_ATTR : VOL_CAP_INT_EXTENDED_SECURITY;
    if (!caps || !(caps->valid[VOL_CAPABILITIES_INTERFACES] & bit))
        return std::nullopt;
    return (caps->capabilities[VOL_CAPABILITIES_INTERFACES] & bit) != 0;
}


bool volumeSupports(const struct statfs& volInfo, VolumeFeature feature) { return volumeHas(volInfo, feature).value_or(false); } //nothrow: false if unknown
}


bool zen::storesExtendedAttributesNatively(int fd) //nothrow
{
    struct statfs volInfo = {};
    return ::fstatfs(fd, &volInfo) != 0 || volumeHas(volInfo, VolumeFeature::nativeXattr) != false;
}


namespace
{


/*  extended attributes: best-effort metadata, never a reason to fail (and discard) a copy whose data is complete
    - copied only to volumes that store them natively: elsewhere (FAT, exFAT, many SMB/NFS shares) macOS emulates them with
      AppleDouble "._<name>" files, which the next comparison would see as target-only items
    - silently skipped where the target can't take them: not supported, not permitted (protected names, e.g. com.apple.rootless),
      invalid name or value for the target
    - any other error (e.g. ERANGE, E2BIG, ENOSPC, EIO) is reported through logExtraError() (the sync log), and the item is kept:
      file_access.h has no warning channel for a copy that succeeded                                                          */
void copyExtendedAttributes(int fdSource, int fdTarget, const Zstring& targetPath) //nothrow
{
    struct statfs volInfo = {};
    if (::fstatfs(fdTarget, &volInfo) != 0 || !volumeSupports(volInfo, VolumeFeature::nativeXattr))
        return;

    if (::fcopyfile(fdSource, fdTarget, nullptr /*state*/, COPYFILE_XATTR) != 0)
    {
        const ErrorCode ec = errno;
        if (ec == ENOTSUP || ec == EOPNOTSUPP || ec == EPERM || ec == EACCES || ec == EINVAL || ec == ENOATTR)
            return;
        logExtraError(replaceCpy(_("Cannot write file attributes of %x."), L"%x", fmtPath(targetPath)) + L"\n\n" +
                      formatSystemError("fcopyfile(COPYFILE_XATTR)", ec));
    }
}


/*  extended ACL (the macOS counterpart of the SELinux context):
    - the target's ACL becomes the source's explicit entries followed by the target's own inherited ones (from its parent folder);
      nothing is written if neither has explicit entries (e.g. a target with only inherited entries stays as it is)
    - acl_set_*() neither opens the target for writing nor changes owner or mode (unlike copyfile(COPYFILE_ACL))
    - volumes without ACLs: nothing to read is no ACL, nothing that can be written is skipped like extended attributes are
    - symlinks: acl_*_link_np() fail with ENOTSUP on APFS, but a descriptor of the link itself (O_SYMLINK) works, like "chmod -h +a" */
void copyAccessControlList(const Zstring& source, const Zstring& target, ProcSymlink procSl) //throw FileError
{
    auto openLink = [](const Zstring& linkPath) { return ::open(linkPath.c_str(), O_RDONLY | O_SYMLINK | O_CLOEXEC); };

    //read an item's ACL; none (or not supported) => empty ACL
    auto getAcl = [&](const Zstring& itemPath, int fdLink, const std::wstring& errorMsg) //throw FileError
    {
        acl_t acl = fdLink != -1 ?
                    ::acl_get_fd_np(fdLink, ACL_TYPE_EXTENDED) :
                    ::acl_get_file(itemPath.c_str(), ACL_TYPE_EXTENDED);
        if (!acl)
        {
            const ErrorCode ec = errno;
            struct stat itemInfo = {};
            if (!(ec == ENOTSUP || ec == EOPNOTSUPP || ec == EINVAL) && //file system without ACLs: like no ACL
                (ec != ENOENT || //"no ACL" is ENOENT, too: tell it from a missing item
                 (fdLink == -1 && ::stat(itemPath.c_str(), &itemInfo) != 0)))
                throw FileError(errorMsg, formatSystemError(fdLink != -1 ? "acl_get_fd_np" : "acl_get_file", ec));

            acl = ::acl_init(0);
            if (!acl)
                THROW_LAST_FILE_ERROR(errorMsg, "acl_init");
        }
        return acl;
    };

    auto forEachEntry = [](acl_t acl, const auto& fun) //fun(acl_entry_t entry, bool inherited)
    {
        acl_entry_t entry = nullptr;
        for (int entryId = ACL_FIRST_ENTRY; ::acl_get_entry(acl, entryId, &entry) == 0; entryId = ACL_NEXT_ENTRY)
        {
            acl_flagset_t flags = nullptr;
            fun(entry, ::acl_get_flagset_np(entry, &flags) == 0 && ::acl_get_flag_np(flags, ACL_ENTRY_INHERITED) == 1);
        }
    };

    int fdSource = -1;
    int fdTarget = -1;
    ZEN_ON_SCOPE_EXIT(if (fdSource != -1) ::close(fdSource));
    ZEN_ON_SCOPE_EXIT(if (fdTarget != -1) ::close(fdTarget));
    if (procSl == ProcSymlink::asLink)
    {
        if ((fdSource = openLink(source)) == -1)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(source)), "open(O_SYMLINK)");
        if ((fdTarget = openLink(target)) == -1)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(target)), "open(O_SYMLINK)");
    }

    const acl_t aclSource = getAcl(source, fdSource, replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(source))); //throw FileError
    ZEN_ON_SCOPE_EXIT(::acl_free(aclSource));
    const acl_t aclTarget = getAcl(target, fdTarget, replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(target))); //throw FileError
    ZEN_ON_SCOPE_EXIT(::acl_free(aclTarget));

    size_t explicitSource = 0;
    size_t explicitTarget = 0;
    forEachEntry(aclSource, [&](acl_entry_t, bool inherited) { if (!inherited) ++explicitSource; });
    forEachEntry(aclTarget, [&](acl_entry_t, bool inherited) { if (!inherited) ++explicitTarget; });
    if (explicitSource == 0 && explicitTarget == 0)
        return; //nothing to copy, nothing to remove

    acl_t aclNew = ::acl_init(0);
    if (!aclNew)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(target)), "acl_init");
    ZEN_ON_SCOPE_EXIT(::acl_free(aclNew));

    bool copyOk = true;
    auto appendEntry = [&](acl_entry_t entry)
    {
        acl_entry_t entryNew = nullptr;
        if (::acl_create_entry(&aclNew, &entryNew) != 0 || ::acl_copy_entry(entryNew, entry) != 0)
            copyOk = false;
    };
    forEachEntry(aclSource, [&](acl_entry_t entry, bool inherited) { if (!inherited) appendEntry(entry); });
    forEachEntry(aclTarget, [&](acl_entry_t entry, bool inherited) { if ( inherited) appendEntry(entry); });
    if (!copyOk)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(target)), "acl_copy_entry");

    if ((fdTarget != -1 ?
         ::acl_set_fd_np(fdTarget, aclNew, ACL_TYPE_EXTENDED) :
         ::acl_set_file(target.c_str(), ACL_TYPE_EXTENDED, aclNew)) != 0)
    {
        const ErrorCode ec = errno;
        struct statfs volInfo = {};
        if ((fdTarget != -1 ? ::fstatfs(fdTarget, &volInfo) : ::statfs(target.c_str(), &volInfo)) == 0 &&
            !volumeSupports(volInfo, VolumeFeature::acl)) //target volume without ACLs: skipped like extended attributes
            return;
        throw FileError(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(target)),
                        formatSystemError(fdTarget != -1 ? "acl_set_fd_np" : "acl_set_file", ec));
    }
}
#endif
}


//copy permissions for files, directories or symbolic links: requires admin rights
void zen::copyItemPermissions(const Zstring& sourcePath, const Zstring& targetPath, ProcSymlink procSl) //throw FileError
{
#if defined ZEN_WIN
    /*  Windows: the item's attributes for now (read-only, hidden, system, archive, not content indexed), the counterpart of the
        mode bits; ACLs and owner (which need the backup and restore privileges) are not copied yet. A link's own attributes
        with ProcSymlink::asLink: GetFileAttributes() doesn't follow links; ProcSymlink::follow copies the attributes of the
        items the links point to (an opened handle).  */
    auto getAttributes = [&](const Zstring& itemPath) -> DWORD //throw SysError
    {
        if (procSl == ProcSymlink::asLink)
            return getFileAttributesPlain(itemPath); //throw SysErrorCode

        const HANDLE hItem = ::CreateFileW(toWinApiPath(itemPath).c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        if (hItem == INVALID_HANDLE_VALUE)
            THROW_LAST_SYS_ERROR("CreateFile");
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

        FILE_BASIC_INFO basicInfo = {};
        if (!::GetFileInformationByHandleEx(hItem, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
            THROW_LAST_SYS_ERROR("GetFileInformationByHandleEx(FileBasicInfo)");
        return basicInfo.FileAttributes;
    };

    DWORD attrSource = 0;
    try { attrSource = getAttributes(sourcePath); /*throw SysError*/ }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(sourcePath)), e.toString()); }

    try
    {
        const DWORD attrTarget = getAttributes(targetPath); //throw SysError
        const DWORD attrNew = (attrTarget & ~copiedFileAttributes) | (attrSource & copiedFileAttributes);
        if (attrNew != attrTarget)
        {
            if (procSl == ProcSymlink::asLink)
            {
                if (!::SetFileAttributesW(toWinApiPath(targetPath).c_str(), attrNew & ~(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)))
                    THROW_LAST_SYS_ERROR("SetFileAttributes");
            }
            else
            {
                const HANDLE hItem = ::CreateFileW(toWinApiPath(targetPath).c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                                   nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
                if (hItem == INVALID_HANDLE_VALUE)
                    THROW_LAST_SYS_ERROR("CreateFile");
                ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

                FILE_BASIC_INFO basicInfo = {}; //zero times: "leave unchanged"
                basicInfo.FileAttributes = attrNew & ~(FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT);
                if (basicInfo.FileAttributes == 0)
                    basicInfo.FileAttributes = FILE_ATTRIBUTE_NORMAL; //0 would mean "leave unchanged"
                if (!::SetFileInformationByHandle(hItem, FileBasicInfo, &basicInfo, sizeof(basicInfo)))
                    THROW_LAST_SYS_ERROR("SetFileInformationByHandle(FileBasicInfo)");
            }
        }
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), e.toString()); }
#else

#ifdef HAVE_SELINUX  //copy SELinux security context
    copySecurityContext(sourcePath, targetPath, procSl); //throw FileError
#endif
#if defined ZEN_MAC //access control list: before owner and mode (setting it needs ownership of the target)
    copyAccessControlList(sourcePath, targetPath, procSl); //throw FileError
#endif

    struct stat fileInfo = {};
    if (procSl == ProcSymlink::follow)
    {
        if (::stat(sourcePath.c_str(), &fileInfo) != 0)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(sourcePath)), "stat");

        if (::chown(targetPath.c_str(), fileInfo.st_uid, fileInfo.st_gid) != 0) // may require admin rights!
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), "chown");

        if (::chmod(targetPath.c_str(), fileInfo.st_mode) != 0)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), "chmod");
    }
    else
    {
        if (::lstat(sourcePath.c_str(), &fileInfo) != 0)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read permissions of %x."), L"%x", fmtPath(sourcePath)), "lstat");

        if (::lchown(targetPath.c_str(), fileInfo.st_uid, fileInfo.st_gid) != 0) // may require admin rights!
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), "lchown");

#if defined ZEN_MAC //macOS has lchmod(): symlinks carry their own permissions
        if (::lchmod(targetPath.c_str(), fileInfo.st_mode) != 0)
            THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), "lchmod");
#else
        try
        {
            if (getItemTypeImpl(targetPath) != ItemType::symlink && //throw SysErrorCode
                //setting access permissions doesn't make sense for symlinks on Linux: there is no lchmod()
                ::chmod(targetPath.c_str(), fileInfo.st_mode) != 0)
                THROW_LAST_SYS_ERROR("chmod");
        }
        catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write permissions of %x."), L"%x", fmtPath(targetPath)), e.toString()); }
#endif
    }

#endif
}


void zen::createDirectory(const Zstring& dirPath) //throw FileError, ErrorTargetExisting
{
    try
    {
        //don't allow creating irregular folders!
        const Zstring dirName = getItemName(dirPath);

        //e.g. "...." https://social.technet.microsoft.com/Forums/windows/en-US/ffee2322-bb6b-4fdf-86f9-8f93cf1fa6cb/
        if (std::all_of(dirName.begin(), dirName.end(), [](Zchar c) { return c == Zstr('.'); }))
            throw SysError(replaceCpy<std::wstring>(L"Invalid folder name %x.", L"%x", fmtPath(dirName)));

#if 0 //not appreciated: https://freefilesync.org/forum/viewtopic.php?t=7509
        if (startsWith(dirName, Zstr(' ')) || //Windows can access these just fine once created!
            endsWith  (dirName, Zstr(' ')))   //
            throw SysError(replaceCpy<std::wstring>(L"Invalid folder name %x starts/ends with space character.", L"%x", fmtPath(dirName)));
#endif

#if defined ZEN_WIN
        if (!::CreateDirectoryW(toWinApiPath(dirPath).c_str(), nullptr /*lpSecurityAttributes: inherited from the parent*/))
        {
            const DWORD ec = ::GetLastError(); //copy before making other system calls!
            std::wstring errorDescr = formatSystemError("CreateDirectory", ec);

            if (ec == ERROR_ALREADY_EXISTS || ec == ERROR_FILE_EXISTS)
                throw ErrorTargetExisting(replaceCpy(_("Cannot create directory %x."), L"%x", fmtPath(dirPath)), errorDescr);

            if (ec == ERROR_INVALID_NAME)
                for (const Zchar c : getItemName(dirPath))
                    if (contains(fileNameForbiddenChars, c))
                    {
                        errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                        break;
                    }
            throw SysError(errorDescr);
        }
#else
        const mode_t mode = S_IRWXU | S_IRWXG | S_IRWXO; //0777 => consider umask!

        if (::mkdir(dirPath.c_str(), mode) != 0)
        {
            const int ec = errno; //copy before making other system calls!
            std::wstring errorDescr = formatSystemError("mkdir", ec);

            if (ec == EEXIST)
                throw ErrorTargetExisting(replaceCpy(_("Cannot create directory %x."), L"%x", fmtPath(dirPath)), errorDescr);

            if (ec == EINVAL)
                for (const Zchar c : getItemName(dirPath))
                    if (contains(fileNameForbiddenChars, c))
                    {
                        errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                        break;
                    }

            throw SysError(errorDescr);
        }
#endif
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot create directory %x."), L"%x", fmtPath(dirPath)), e.toString()); }
}


void zen::createDirectoryIfMissingRecursion(const Zstring& dirPath) //throw FileError
{
    auto getItemType2 = [&](const Zstring& itemPath) //throw FileError
    {
        try
        { return getItemTypeImpl(itemPath); } //throw SysErrorCode
        catch (const SysErrorCode& e) //need to add context!
        {
            throw FileError(replaceCpy(_("Cannot create directory %x."), L"%x", fmtPath(dirPath)),
                            replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(getParentFolderPath(itemPath) ? getItemName(itemPath) : itemPath)) + L'\n' +
                            e.toString());
        }
    };

    try
    {
        //- path most likely already exists (see: versioning, base folder, log file path) => check first
        //- do NOT use getItemTypeIfExists()! race condition when multiple threads are calling createDirectoryIfMissingRecursion(): https://freefilesync.org/forum/viewtopic.php?t=10137#p38062
        //- find first existing + accessible parent folder (backwards iteration):
        Zstring dirPathEx = dirPath;
        RingBuffer<Zstring> dirNames; //caveat: 1. might have been created in the meantime 2. getItemType2() may have failed with access error
        for (;;)
            try
            {
                if (getItemType2(dirPathEx) == ItemType::file /*obscure, but possible*/) //throw FileError
                    throw SysError(replaceCpy(_("The name %x is already used by another item."), L"%x", fmtPath(getItemName(dirPathEx))));
                break;
            }
            catch (FileError&) //not yet existing or access error
            {
                const std::optional<Zstring>& parentPath = getParentFolderPath(dirPathEx);
                if (!parentPath)//device root => quick access test
                    throw;
                dirNames.push_front(getItemName(dirPathEx));
                dirPathEx = *parentPath;
            }
        //-----------------------------------------------------------

        Zstring dirPathNew = dirPathEx;
        for (const Zstring& dirName : dirNames)
            try
            {
                dirPathNew = appendPath(dirPathNew, dirName);

                createDirectory(dirPathNew); //throw FileError
            }
            catch (FileError&)
            {
                try
                {
                    if (getItemType2(dirPathNew) == ItemType::file /*obscure, but possible*/) //throw FileError
                        throw SysError(replaceCpy(_("The name %x is already used by another item."), L"%x", fmtPath(getItemName(dirPathNew))));
                    else
                        continue; //already existing => possible, if createDirectoryIfMissingRecursion() is run in parallel
                }
                catch (FileError&) {} //not yet existing or access error

                throw;
            }
    }
    catch (const SysError& e)
    {
        throw FileError(replaceCpy(_("Cannot create directory %x."), L"%x", fmtPath(dirPath)), e.toString());
    }
}


void zen::copyDirectoryAttributes(const Zstring& sourcePath, const Zstring& targetPath) //throw FileError
{
    //do NOT copy attributes for volume root paths which return as: FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM | FILE_ATTRIBUTE_DIRECTORY
    //https://freefilesync.org/forum/viewtopic.php?t=5550
    if (!getParentFolderPath(sourcePath)) //=> root path
        return;

#if defined ZEN_MAC //extended attributes (Finder tags/info, custom icons, ...), like copyNewFile() does for files: best effort
    struct statfs volInfo = {};
    if (::statfs(targetPath.c_str(), &volInfo) != 0 || !volumeSupports(volInfo, VolumeFeature::nativeXattr))
        return;

    auto openDir = [](const Zstring& dirPath) -> std::optional<int>
    {
        const int fd = ::open(dirPath.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC); //own descriptors: copyfile() would open them without O_CLOEXEC
        if (fd != -1)
            return fd;
        if (const ErrorCode ec = errno; ec != EACCES && ec != EPERM) //not readable: skip like extended attributes the target can't take
            logExtraError(replaceCpy(_("Cannot write file attributes of %x."), L"%x", fmtPath(dirPath)) + L"\n\n" + formatSystemError("open", ec));
        return std::nullopt;
    };
    const std::optional<int> fdSource = openDir(sourcePath);
    if (!fdSource)
        return;
    ZEN_ON_SCOPE_EXIT(::close(*fdSource));
    const std::optional<int> fdTarget = openDir(targetPath);
    if (!fdTarget)
        return;
    ZEN_ON_SCOPE_EXIT(::close(*fdTarget));

    copyExtendedAttributes(*fdSource, *fdTarget, targetPath); //nothrow
#elif defined ZEN_WIN //the folder's attributes (hidden, system, ...), like copyNewFile() for files
    try
    {
        const DWORD attrSource = getFileAttributesPlain(sourcePath); //throw SysErrorCode
        const DWORD attrTarget = getFileAttributesPlain(targetPath); //throw SysErrorCode
        const DWORD attrNew = (attrTarget & ~copiedFileAttributes) | (attrSource & copiedFileAttributes);
        if (attrNew != attrTarget && !::SetFileAttributesW(toWinApiPath(targetPath).c_str(), attrNew & ~FILE_ATTRIBUTE_DIRECTORY))
            THROW_LAST_SYS_ERROR("SetFileAttributes");
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write file attributes of %x."), L"%x", fmtPath(targetPath)), e.toString()); }
#endif
}


#if defined ZEN_WIN
namespace
{
//an NTFS junction (mount point) at linkPath to the absolute folder path targetPath: a new empty folder with reparse data
void createJunction(const Zstring& linkPath, const Zstring& targetPath) //throw SysError
{
    const std::wstring printName = utfTo<std::wstring>(targetPath);
    std::wstring targetNt = toWinApiPath(targetPath); //"\\?\C:\folder" (or a path Win32 would resolve, which a junction can't hold)
    if (startsWith(targetNt, LR"(\\?\)"))
        targetNt.erase(0, 4);
    const std::wstring substituteName = LR"(\??\)" + targetNt; //the NT path: "\??\C:\folder"

    const size_t pathBytes = (substituteName.size() + 1 + printName.size() + 1) * sizeof(WCHAR);
    const size_t headerBytes = offsetof(ReparseDataSymlink, flags); //a junction has no flags field: its path buffer starts there
    std::vector<std::byte> buf(headerBytes + pathBytes);
    if (buf.size() > MAXIMUM_REPARSE_DATA_BUFFER_SIZE)
        throw SysError(formatSystemError("DeviceIoControl(FSCTL_SET_REPARSE_POINT)", L"", L"Target path too long."));

    auto& data = *reinterpret_cast<ReparseDataSymlink*>(buf.data());
    data.reparseTag           = IO_REPARSE_TAG_MOUNT_POINT;
    data.reparseDataLength    = static_cast<WORD>(buf.size() - offsetof(ReparseDataSymlink, substituteNameOffset));
    data.substituteNameOffset = 0;
    data.substituteNameLength = static_cast<WORD>(substituteName.size() * sizeof(WCHAR));
    data.printNameOffset      = static_cast<WORD>((substituteName.size() + 1) * sizeof(WCHAR));
    data.printNameLength      = static_cast<WORD>(printName.size() * sizeof(WCHAR));
    auto* pathBuffer = reinterpret_cast<WCHAR*>(buf.data() + headerBytes);
    std::copy(substituteName.begin(), substituteName.end(), pathBuffer);
    std::copy(printName.begin(), printName.end(), pathBuffer + substituteName.size() + 1);

    const std::wstring linkPathW = toWinApiPath(linkPath);
    if (!::CreateDirectoryW(linkPathW.c_str(), nullptr))
        THROW_LAST_SYS_ERROR("CreateDirectory");
    ZEN_ON_SCOPE_FAIL(::RemoveDirectoryW(linkPathW.c_str()));

    const HANDLE hDir = ::CreateFileW(linkPathW.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (hDir == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hDir));

    DWORD bytesReturned = 0;
    if (!::DeviceIoControl(hDir, FSCTL_SET_REPARSE_POINT, buf.data(), static_cast<DWORD>(buf.size()), nullptr, 0, &bytesReturned, nullptr))
        THROW_LAST_SYS_ERROR("DeviceIoControl(FSCTL_SET_REPARSE_POINT)");
}
}
#endif


void zen::copySymlink(const Zstring& sourcePath, const Zstring& targetPath) //throw FileError
{
#if defined ZEN_WIN
    SymlinkRawContent linkContent{};
    try //harmonize with NativeFileSystem::equalSymlinkContentForSameAfsType()
    {
        linkContent = getSymlinkRawContent_impl(sourcePath); //throw SysError; accept broken symlinks

        if (linkContent.isJunction)
            createJunction(targetPath, linkContent.targetPath); //throw SysError
        else
        {
            //a link to a folder is a folder itself: the target gets the same kind (the source's target may not exist)
            const bool folderLink = (getFileAttributesPlain(sourcePath) & FILE_ATTRIBUTE_DIRECTORY) != 0; //throw SysErrorCode
            const std::wstring targetPathW = toWinApiPath(targetPath);
            const std::wstring linkTargetW = utfTo<std::wstring>(linkContent.targetPath); //as is: a relative target stays relative

            //unprivileged: Windows 10 1703+ in developer mode, otherwise an elevated process is needed (ERROR_PRIVILEGE_NOT_HELD)
            DWORD flags = (folderLink ? SYMBOLIC_LINK_FLAG_DIRECTORY : 0) | SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
            if (!::CreateSymbolicLinkW(targetPathW.c_str(), linkTargetW.c_str(), flags))
            {
                if (::GetLastError() != ERROR_INVALID_PARAMETER) //a system that doesn't know the flag
                    THROW_LAST_SYS_ERROR("CreateSymbolicLink");
                flags &= ~SYMBOLIC_LINK_FLAG_ALLOW_UNPRIVILEGED_CREATE;
                if (!::CreateSymbolicLinkW(targetPathW.c_str(), linkTargetW.c_str(), flags))
                    THROW_LAST_SYS_ERROR("CreateSymbolicLink");
            }
        }
    }
    catch (const SysError& e)
    {
        throw FileError(replaceCpy(replaceCpy(_("Cannot copy symbolic link %x to %y."), L"%x", L'\n' + fmtPath(sourcePath)), L"%y", L'\n' + fmtPath(targetPath)), e.toString());
    }

    //allow only consistent objects to be created -> don't place before CreateSymbolicLink(); targetPath may already exist!
    ZEN_ON_SCOPE_FAIL(try { removeSymlinkPlain(targetPath); }
    catch (const FileError& e) { logExtraError(e.toString()); });

    //file times: essential for syncing a symlink: enforce this! (don't just try!) GetFileAttributesEx(): the link's own data
    WIN32_FILE_ATTRIBUTE_DATA sourceInfo = {};
    if (!::GetFileAttributesExW(toWinApiPath(sourcePath).c_str(), GetFileExInfoStandard, &sourceInfo))
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(sourcePath)), "GetFileAttributesEx");

    setFileTimeNative(targetPath, sourceInfo.ftLastWriteTime, ProcSymlink::asLink); //throw FileError
#else
    SymlinkRawContent linkContent{};
    try //harmonize with NativeFileSystem::equalSymlinkContentForSameAfsType()
    {
        linkContent = getSymlinkRawContent_impl(sourcePath); //throw SysError; accept broken symlinks

        if (::symlink(linkContent.targetPath.c_str(), targetPath.c_str()) != 0)
            THROW_LAST_SYS_ERROR("symlink");
    }
    catch (const SysError& e)
    {
        throw FileError(replaceCpy(replaceCpy(_("Cannot copy symbolic link %x to %y."), L"%x", L'\n' + fmtPath(sourcePath)), L"%y", L'\n' + fmtPath(targetPath)), e.toString());
    }

    //allow only consistent objects to be created -> don't place before ::symlink(); targetPath may already exist!
    ZEN_ON_SCOPE_FAIL(try { removeSymlinkPlain(targetPath); }
                          catch (const FileError& e) { logExtraError(e.toString()); });

    //file times: essential for syncing a symlink: enforce this! (don't just try!)
    struct stat sourceInfo = {};
    if (::lstat(sourcePath.c_str(), &sourceInfo) != 0)
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(sourcePath)), "lstat");

    setFileTimeNative(targetPath, sourceInfo.st_mtim, ProcSymlink::asLink); //throw FileError
#endif
}


FileCopyResult zen::copyNewFile(const Zstring& sourceFile, const Zstring& targetFile, //throw FileError, ErrorTargetExisting, (ErrorFileLocked), X
                                const IoCallback& notifyUnbufferedIO /*throw X*/)
{
#if defined ZEN_WIN
    int64_t totalBytesNotified = 0;
    IOCallbackDivider notifyIoDiv(notifyUnbufferedIO, totalBytesNotified);

    FileInputPlain fileIn(sourceFile); //throw FileError, ErrorFileLocked

    const BY_HANDLE_FILE_INFORMATION& sourceInfo = fileIn.getStatBuffered(); //throw FileError
    const uint64_t sourceSize = (static_cast<uint64_t>(sourceInfo.nFileSizeHigh) << 32) | sourceInfo.nFileSizeLow;
    auto getFileIndex = [](const BY_HANDLE_FILE_INFORMATION& fi) { return (static_cast<FileIndex>(fi.nFileIndexHigh) << 32) | fi.nFileIndexLow; };

    //CREATE_NEW: fails if the target exists, like O_EXCL; DELETE: FileOutputPlain removes an unfinished file through its handle
    const HANDLE hTarget = ::CreateFileW(toWinApiPath(targetFile).c_str(), GENERIC_WRITE | DELETE, FILE_SHARE_DELETE, nullptr,
                                         CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hTarget == INVALID_HANDLE_VALUE)
    {
        const DWORD ec = ::GetLastError(); //copy before making other system calls!
        const std::wstring errorMsg = replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(targetFile));
        std::wstring errorDescr = formatSystemError("CreateFile", ec);

        if (ec == ERROR_FILE_EXISTS || ec == ERROR_ALREADY_EXISTS)
            throw ErrorTargetExisting(errorMsg, errorDescr);

        if (ec == ERROR_INVALID_NAME)
            for (const Zchar c : getItemName(targetFile))
                if (contains(fileNameForbiddenChars, c))
                {
                    errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                    break;
                }
        throw FileError(errorMsg, errorDescr);
    }
    FileOutputPlain fileOut(hTarget, targetFile); //pass ownership

    fileOut.reserveSpace(sourceSize); //throw FileError

    unbufferedStreamCopy([&](void* buffer, size_t bytesToRead)
    {
        const size_t bytesRead = fileIn.tryRead(buffer, bytesToRead); //throw FileError, ErrorFileLocked
        notifyIoDiv(bytesRead); //throw X
        return bytesRead;
    },
    fileIn.getBlockSize() /*throw FileError*/,

    [&](const void* buffer, size_t bytesToWrite)
    {
        const size_t bytesWritten = fileOut.tryWrite(buffer, bytesToWrite); //throw FileError
        notifyIoDiv(bytesWritten); //throw X
        return bytesWritten;
    },
    fileOut.getBlockSize() /*throw FileError*/); //throw FileError, X

    const FileIndex targetFileIdx = getFileIndex(fileOut.getStatBuffered()); //throw FileError

    fileOut.close(); //throw FileError

    std::optional<FileError> errorModTime;
    try
    {
        //like on Linux and macOS, after close(): an SMB server may set the modification time when the handle is closed
        setFileTimeNative(targetFile, sourceInfo.ftLastWriteTime, ProcSymlink::follow); //throw FileError
    }
    catch (const FileError& e) { errorModTime = e; /*might slice derived class?*/ }

    /*  the source's attributes (read-only, hidden, ...), the counterpart of the mode bits Linux and macOS set when they create the file:
        last, after close(): a file that is read-only already couldn't be deleted through its handle if anything before failed.
        A failure removes the copy, so that no file is left with the wrong attributes. Alternate data streams are not copied (yet).  */
    if (const DWORD attr = sourceInfo.dwFileAttributes & copiedFileAttributes;
        !::SetFileAttributesW(toWinApiPath(targetFile).c_str(), attr != 0 ? attr : FILE_ATTRIBUTE_NORMAL))
    {
        const DWORD ec = ::GetLastError();
        try { removeFilePlain(targetFile); /*throw FileError*/ }
        catch (const FileError& e) { logExtraError(e.toString()); }
        throw FileError(replaceCpy(_("Cannot write file attributes of %x."), L"%x", fmtPath(targetFile)), formatSystemError("SetFileAttributes", ec));
    }

    return
    {
        .fileSize      = sourceSize,
        .sourceModTime = sourceInfo.ftLastWriteTime,
        .sourceFileIdx = getFileIndex(sourceInfo),
        .targetFileIdx = targetFileIdx,
        .errorModTime  = errorModTime,
    };
#else
    int64_t totalBytesNotified = 0;
    IOCallbackDivider notifyIoDiv(notifyUnbufferedIO, totalBytesNotified);

    FileInputPlain fileIn(sourceFile); //throw FileError, (ErrorFileLocked -> Windows-only)

    const struct stat& sourceInfo = fileIn.getStatBuffered(); //throw FileError

    //analog to "cp" which copies "mode" (considering umask) by default:
    const mode_t mode = (sourceInfo.st_mode & (S_IRWXU | S_IRWXG | S_IRWXO)) |
                        S_IWUSR;//macOS: S_IWUSR apparently needed to write extended attributes (see copyfile() function)
    //Linux: not needed even for the setFileTime() below! (tested with source file having different user/group!)

    //=> need copyItemPermissions() only for "chown" and umask-agnostic permissions
    const int fdTarget = ::open(targetFile.c_str(), O_CREAT | O_EXCL | O_WRONLY | O_CLOEXEC, mode);
    if (fdTarget == -1)
    {
        const int ec = errno; //copy before making other system calls!
        const std::wstring errorMsg = replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(targetFile));
        std::wstring errorDescr = formatSystemError("open", ec);

        if (ec == EEXIST)
            throw ErrorTargetExisting(errorMsg, errorDescr);

        if (ec == EINVAL)
            for (const Zchar c : getItemName(targetFile))
                if (contains(fileNameForbiddenChars, c))
                {
                    errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                    break;
                }

        throw FileError(errorMsg, errorDescr);
    }
    FileOutputPlain fileOut(fdTarget, targetFile); //pass ownership

    //preallocate disk space + reduce fragmentation
    fileOut.reserveSpace(sourceInfo.st_size); //throw FileError

    const size_t blockSizeIn  = fileIn .getBlockSize(); //throw FileError
    const size_t blockSizeOut = fileOut.getBlockSize(); //

        //Linux: benefit of application-level prefetching yet to be demonstrated. Until then, keep it simple:

        //command line tool "cp": https://github.com/coreutils/coreutils/blob/master/src/cp.c
        //possible improvement? copy_file_range() performs an in-kernel copy: https://github.com/coreutils/coreutils/blob/17479ef60c8edbd2fe8664e31a7f69704f0cd221/src/copy.c#L342
        unbufferedStreamCopy([&](void* buffer, size_t bytesToRead)
        {
            const size_t bytesRead = fileIn.tryRead(buffer, bytesToRead); //throw FileError, (ErrorFileLocked)
            notifyIoDiv(bytesRead); //throw X
            return bytesRead;
        },
                             blockSizeIn,

                             [&](const void* buffer, size_t bytesToWrite)
        {
            const size_t bytesWritten = fileOut.tryWrite(buffer, bytesToWrite); //throw FileError
            notifyIoDiv(bytesWritten); //throw X
            return bytesWritten;
        },
                             blockSizeOut); //throw FileError, X

#if defined ZEN_MAC //extended attributes (incl. resource forks, Finder info): not part of the byte count, like on Windows ADS
    copyExtendedAttributes(fileIn.getHandle(), fileOut.getHandle(), targetFile); //nothrow
#endif

#if 0
    //clean file system cache: needed at all? no user complaints at all so far!!!
    //posix_fadvise(POSIX_FADV_DONTNEED) does nothing, unless data was already read from/written to disk: https://insights.oetiker.ch/linux/fadvise/
    //    => should be "most" of the data at this point => good enough?
    if (::posix_fadvise(fileIn.getHandle(), 0 /*offset*/, 0 /*len*/, POSIX_FADV_DONTNEED) != 0) //"len == 0" means "end of the file"
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot read file %x."), L"%x", fmtPath(sourceFile)), "posix_fadvise(POSIX_FADV_DONTNEED)");
    if (::posix_fadvise(fileOut.getHandle(), 0 /*offset*/, 0 /*len*/, POSIX_FADV_DONTNEED) != 0) //"len == 0" means "end of the file"
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(targetFile)), "posix_fadvise(POSIX_FADV_DONTNEED)");
#endif

    const auto targetFileIdx = fileOut.getStatBuffered().st_ino; //throw FileError

    //close output file handle; also good place to catch errors when closing stream!
    fileOut.close(); //throw FileError
    //==========================================================================================================
    //take over fileOut ownership => from this point on, WE are responsible for calling removeFilePlain() on error!!
    // not needed *currently*! see below: ZEN_ON_SCOPE_FAIL(try { removeFilePlain(targetFile); } catch (FileError&) {});
    //===========================================================================================================
    std::optional<FileError> errorModTime;
    try
    {
        /*  we cannot set target modTime while the file handle is still open (e.g. via ::futimes):
            Samba shares flush data during handle close() which often sets modTime to current time
            Linux: https://bugs.debian.org/cgi-bin/bugreport.cgi?bug=340236
                   http://comments.gmane.org/gmane.linux.file-systems.cifs/2854
            macOS: https://freefilesync.org/forum/viewtopic.php?t=356             */
        setFileTimeNative(targetFile, sourceInfo.st_mtim, ProcSymlink::follow); //throw FileError

    }
    catch (const FileError& e) { errorModTime = e; /*might slice derived class?*/ }

    return
    {
        .fileSize      = makeUnsigned(sourceInfo.st_size),
        .sourceModTime = sourceInfo.st_mtim,
        .sourceFileIdx = sourceInfo.st_ino,
        .targetFileIdx = targetFileIdx,
        .errorModTime  = errorModTime,
    };
#endif
}


