// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include "file_error.h"
#include "file_path.h"

#if defined ZEN_WIN
    #include "win.h"
    #include <winioctl.h> //FSCTL_GET_REPARSE_POINT
#else
    #include <unistd.h>
    #include <stdlib.h> //realpath
#endif

namespace zen
{

struct SymlinkRawContent
{
    Zstring targetPath;
#if defined ZEN_WIN
    bool isJunction = false; //an NTFS mount point ("junction"): always absolute, to a folder; read like a symlink
#endif
};
SymlinkRawContent getSymlinkRawContent(const Zstring& linkPath); //throw FileError

Zstring getSymlinkResolvedPath(const Zstring& linkPath); //throw FileError
}









//################################ implementation ################################


namespace zen
{
namespace
{
#if defined ZEN_WIN
/*  The reparse data of symlinks and junctions (ntifs.h's REPARSE_DATA_BUFFER, which is not in the Win32 headers): the substitute
    name is the target as NT path ("\\??\\C:\\folder" or relative), the print name the same for humans ("C:\\folder"); offsets and
    lengths are in bytes, from PathBuffer.  */
struct ReparseDataSymlink
{
    DWORD  reparseTag;
    WORD   reparseDataLength;
    WORD   reserved;
    WORD   substituteNameOffset;
    WORD   substituteNameLength;
    WORD   printNameOffset;
    WORD   printNameLength;
    ULONG  flags; //symlinks only: SYMLINK_FLAG_RELATIVE (1); junctions (mount points) have no flags
    WCHAR  pathBuffer[1];
};


SymlinkRawContent getSymlinkRawContent_impl(const Zstring& linkPath) //throw SysError
{
    const HANDLE hLink = ::CreateFileW(toWinApiPath(linkPath).c_str(),
                                       0,                                                      //dwDesiredAccess: only the reparse data
                                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, //dwShareMode
                                       nullptr,                                                //lpSecurityAttributes
                                       OPEN_EXISTING,                                          //dwCreationDisposition
                                       FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, //the link itself; folders need backup semantics
                                       nullptr);
    if (hLink == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hLink));

    std::vector<std::byte> buf(MAXIMUM_REPARSE_DATA_BUFFER_SIZE);
    DWORD bytesReturned = 0;
    if (!::DeviceIoControl(hLink, FSCTL_GET_REPARSE_POINT, nullptr, 0, buf.data(), static_cast<DWORD>(buf.size()), &bytesReturned, nullptr))
        THROW_LAST_SYS_ERROR("DeviceIoControl(FSCTL_GET_REPARSE_POINT)");

    const auto& data = *reinterpret_cast<const ReparseDataSymlink*>(buf.data());
    const bool isJunction = data.reparseTag == IO_REPARSE_TAG_MOUNT_POINT;
    if (data.reparseTag != IO_REPARSE_TAG_SYMLINK && !isJunction)
        throw SysError(formatSystemError("DeviceIoControl(FSCTL_GET_REPARSE_POINT)", L"",
                                         L"Not a symbolic link or junction. Reparse tag: 0x" + printNumber<std::wstring>(L"%08x", static_cast<unsigned int>(data.reparseTag))));

    //a junction's reparse data has no flags field: its path buffer starts where a symlink's flags are
    const auto* pathBuffer = reinterpret_cast<const std::byte*>(isJunction ? reinterpret_cast<const WCHAR*>(&data.flags) : data.pathBuffer);
    const auto* bufEnd = buf.data() + std::min<size_t>(bytesReturned, buf.size());
    auto getName = [&](WORD offset, WORD length) -> std::wstring_view
    {
        const std::byte* nameBegin = pathBuffer + offset;
        if (nameBegin + length > bufEnd || length % sizeof(WCHAR) != 0)
            throw SysError(formatSystemError("DeviceIoControl(FSCTL_GET_REPARSE_POINT)", L"", L"Invalid reparse data."));
        return {reinterpret_cast<const WCHAR*>(nameBegin), length / sizeof(WCHAR)};
    };
    std::wstring_view target = getName(data.printNameOffset, data.printNameLength);
    if (target.empty()) //print name is optional: fall back to the substitute name without its NT prefix
    {
        target = getName(data.substituteNameOffset, data.substituteNameLength);
        if (startsWith(target, LR"(\??\)"))
            target.remove_prefix(4);
    }
    return {.targetPath = fromWinApiPath(target), .isJunction = isJunction};
}


Zstring getSymlinkResolvedPath_impl(const Zstring& linkPath) //throw SysError
{
    const HANDLE hItem = ::CreateFileW(toWinApiPath(linkPath).c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS /*follows links; folders need it*/, nullptr);
    if (hItem == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hItem));

    std::wstring buf(MAX_PATH, L'\0');
    for (;;)
    {
        const DWORD charsWritten = ::GetFinalPathNameByHandleW(hItem, buf.data(), static_cast<DWORD>(buf.size()), FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
        if (charsWritten == 0)
            THROW_LAST_SYS_ERROR("GetFinalPathNameByHandle");
        if (charsWritten < buf.size())
            return fromWinApiPath(std::wstring_view(buf.data(), charsWritten)); //\\?\C:\folder => C:\folder
        buf.resize(charsWritten); //too small: the size needed, including the terminating null
    }
}
#else
//retrieve raw target data of symlink or junction
SymlinkRawContent getSymlinkRawContent_impl(const Zstring& linkPath) //throw SysError
{
    const size_t bufSize = 10000;
    std::vector<char> buf(bufSize);

    const ssize_t bytesWritten = ::readlink(linkPath.c_str(), buf.data(), bufSize);
    if (bytesWritten < 0)
        THROW_LAST_SYS_ERROR("readlink");

    ASSERT_SYSERROR(makeUnsigned(bytesWritten) <= bufSize); //better safe than sorry

    if (makeUnsigned(bytesWritten) == bufSize) //detect truncation; not an error for readlink!
        throw SysError(formatSystemError("readlink", L"", L"Buffer truncated."));

    return {.targetPath = Zstring(buf.data(), bytesWritten)}; //readlink does not append 0-termination!
}


Zstring getSymlinkResolvedPath_impl(const Zstring& linkPath) //throw SysError
{
    char* targetPath = ::realpath(linkPath.c_str(), nullptr /*resolved_path*/);
    if (!targetPath)
        THROW_LAST_SYS_ERROR("realpath");
    ZEN_ON_SCOPE_EXIT(::free(targetPath));
    return targetPath;
}
#endif
}


inline
SymlinkRawContent getSymlinkRawContent(const Zstring& linkPath)
{
    try
    {
        return getSymlinkRawContent_impl(linkPath); //throw SysError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot resolve symbolic link %x."), L"%x", fmtPath(linkPath)), e.toString()); }
}


inline
Zstring getSymlinkResolvedPath(const Zstring& linkPath)
{
    try
    {
        return getSymlinkResolvedPath_impl(linkPath); //throw SysError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot determine final path for %x."), L"%x", fmtPath(linkPath)), e.toString()); }
}

}
