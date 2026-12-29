// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of zen/file_traverser.h (Linux and macOS: file_traverser.cpp)
#include "file_traverser.h"
#include "file_error.h"
#include "file_access.h"

#if defined ZEN_WIN
#include "win.h"

using namespace zen;


void zen::traverseFolder(const Zstring& dirPath,
                         const std::function<void(const FileInfo&    fi)>& onFile,
                         const std::function<void(const FolderInfo&  fi)>& onFolder,
                         const std::function<void(const SymlinkInfo& si)>& onSymlink) //throw FileError
{
    /*  FindFirstFileEx() returns each item's attributes, size and times with its name, so no per-item call as with lstat():
        - FindExInfoBasic: no 8.3 short names; FIND_FIRST_EX_LARGE_FETCH: bigger buffer per kernel call
        - a link's own data (not its target's), like lstat(); links are reparse points with the tag of a symlink or junction;
          other reparse points (cloud files, deduplication) are reported as the files and folders they are
        - times are FILETIME (UTC), rounded down to seconds like the st_mtime of Linux and macOS  */
    const Zstring searchPath = appendPath(dirPath, Zstr("*"));

    WIN32_FIND_DATAW findData = {};
    const HANDLE hFind = ::FindFirstFileExW(toWinApiPath(searchPath).c_str(), FindExInfoBasic, &findData, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (hFind == INVALID_HANDLE_VALUE)
    {
        const DWORD ec = ::GetLastError();
        if (ec == ERROR_FILE_NOT_FOUND) //"no matching files": an empty volume root (folders always have "." and "..")
            return;
        throw FileError(replaceCpy(_("Cannot open directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("FindFirstFileEx", ec));
    }
    ZEN_ON_SCOPE_EXIT(::FindClose(hFind));

    for (;;)
    {
        const wchar_t* itemNameRaw = findData.cFileName;

        //don't return "." and ".."
        if (!(itemNameRaw[0] == L'.' &&
              (itemNameRaw[1] == 0 || (itemNameRaw[1] == L'.' && itemNameRaw[2] == 0))))
        {
            const Zstring itemName = utfTo<Zstring>(itemNameRaw);
            if (itemName.empty())
                throw FileError(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("FindNextFile", L"", L"Folder contains an item without name."));

            const Zstring itemPath = appendPath(dirPath, itemName);
            const time_t modTime = nativeFileTimeToTimeT(findData.ftLastWriteTime);

            const bool isLink = (findData.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) &&
                                (findData.dwReserved0 == IO_REPARSE_TAG_SYMLINK || findData.dwReserved0 == IO_REPARSE_TAG_MOUNT_POINT); //dwReserved0: the reparse tag
            if (isLink) //unlike Linux, Windows tells file and folder links apart (FILE_ATTRIBUTE_DIRECTORY): both are reported as symlinks
            {
                if (onSymlink)
                    onSymlink({itemName, itemPath, modTime});
            }
            else if (findData.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)
            {
                if (onFolder)
                    onFolder({itemName, itemPath});
            }
            else
            {
                if (onFile)
                    onFile({itemName, itemPath, (static_cast<uint64_t>(findData.nFileSizeHigh) << 32) | findData.nFileSizeLow, modTime});
            }
        }

        if (!::FindNextFileW(hFind, &findData))
        {
            const DWORD ec = ::GetLastError();
            if (ec == ERROR_NO_MORE_FILES) //no more items
                return;
            throw FileError(replaceCpy(_("Cannot read directory %x."), L"%x", fmtPath(dirPath)), formatSystemError("FindNextFile", ec));
            //don't retry but restart dir traversal on error! https://devblogs.microsoft.com/oldnewthing/20140612-00/?p=753/
        }
    }
}
#endif
