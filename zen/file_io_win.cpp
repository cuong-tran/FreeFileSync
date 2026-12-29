// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of FileBase, FileInputPlain and FileOutputPlain (zen/file_io.h); the rest of file_io.h is in file_io.cpp
#include "file_io.h"
#include "build_info.h"

#if defined ZEN_WIN
#include "win.h"

using namespace zen;


size_t FileBase::getBlockSize() //throw FileError
{
    //Windows has no st_blksize: the file system's cluster size would be the counterpart, but reads and writes of 256 KB
    //(defaultBlockSize, a multiple of every cluster size) are what CopyFileEx() uses, too
    if (blockSizeBuf_ == 0)
        blockSizeBuf_ = defaultBlockSize;
    return blockSizeBuf_;
}


const BY_HANDLE_FILE_INFORMATION& FileBase::getStatBuffered() //throw FileError
{
    if (!statBuf_)
        try
        {
            if (hFile_ == invalidFileHandle)
                throw SysError(L"Contract error: getStatBuffered() called after close().");

            BY_HANDLE_FILE_INFORMATION fileInfo = {};
            if (!::GetFileInformationByHandle(hFile_, &fileInfo))
                THROW_LAST_SYS_ERROR("GetFileInformationByHandle");
            statBuf_ = fileInfo;
        }
        catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file attributes of %x."), L"%x", fmtPath(filePath_)), e.toString()); }

    return *statBuf_;
}


FileBase::~FileBase()
{
    if (hFile_ != invalidFileHandle)
        try
        {
            close(); //throw FileError
        }
        catch (const FileError& e) { logExtraError(e.toString()); }
}


void FileBase::close() //throw FileError
{
    try
    {
        if (hFile_ == invalidFileHandle)
            throw SysError(L"Contract error: close() called more than once.");
        if (!::CloseHandle(hFile_))
            THROW_LAST_SYS_ERROR("CloseHandle");
        hFile_ = invalidFileHandle; //do NOT set on error! => ~FileOutputPlain() still wants to (try to) delete the file!
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(getFilePath())), e.toString()); }
}

//----------------------------------------------------------------------------------------------------

namespace
{
std::pair<FileBase::FileHandle, BY_HANDLE_FILE_INFORMATION> openHandleForRead(const Zstring& filePath) //throw FileError, ErrorFileLocked
{
    try
    {
        /*  FILE_SHARE_READ | FILE_SHARE_DELETE, but not FILE_SHARE_WRITE: a file another program has open for writing can't be read
            consistently => ERROR_SHARING_VIOLATION => ErrorFileLocked (which Volume Shadow Copy would answer, once it exists).
            FILE_FLAG_SEQUENTIAL_SCAN: larger read-ahead, like POSIX_FADV_SEQUENTIAL. Follows links, like open().  */
        const HANDLE hFile = ::CreateFileW(toWinApiPath(filePath).c_str(),
                                           GENERIC_READ,
                                           FILE_SHARE_READ | FILE_SHARE_DELETE,
                                           nullptr,
                                           OPEN_EXISTING,
                                           FILE_FLAG_SEQUENTIAL_SCAN,
                                           nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            const DWORD ec = ::GetLastError(); //copy before making other system calls!
            const std::wstring errorMsg = replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(filePath));
            if (ec == ERROR_SHARING_VIOLATION || ec == ERROR_LOCK_VIOLATION)
                throw ErrorFileLocked(errorMsg, formatSystemError("CreateFile", ec));
            throw FileError(errorMsg, formatSystemError("CreateFile", ec));
        }
        ZEN_ON_SCOPE_FAIL(::CloseHandle(hFile));

        //device files and pipes (\\.\pipe\..., CON) can block in ReadFile(), like a FIFO in open() on Linux
        if (const DWORD fileType = ::GetFileType(hFile); fileType != FILE_TYPE_DISK)
            throw SysError(_("Unsupported item type.") + L" [" + (fileType == FILE_TYPE_PIPE ? L"pipe" : fileType == FILE_TYPE_CHAR ? L"character device" :
                                                                  L"type " + numberTo<std::wstring>(fileType)) + L']');

        BY_HANDLE_FILE_INFORMATION fileInfo = {};
        if (!::GetFileInformationByHandle(hFile, &fileInfo))
            THROW_LAST_SYS_ERROR("GetFileInformationByHandle");

        return {hFile /*pass ownership*/, fileInfo};
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(filePath)), e.toString()); }
}
}


FileInputPlain::FileInputPlain(const Zstring& filePath) :
    FileInputPlain(openHandleForRead(filePath), filePath) {} //throw FileError, ErrorFileLocked


FileInputPlain::FileInputPlain(const std::pair<FileBase::FileHandle, FileBase::StatBuffer>& fileDetails, const Zstring& filePath) :
    FileInputPlain(fileDetails.first, filePath)
{
    setStatBuffered(fileDetails.second);
}


FileInputPlain::FileInputPlain(FileHandle handle, const Zstring& filePath) :
    FileBase(handle, filePath) {} //read-ahead: FILE_FLAG_SEQUENTIAL_SCAN when the handle is opened


//may return short, only 0 means EOF! =>  CONTRACT: bytesToRead > 0!
size_t FileInputPlain::tryRead(void* buffer, size_t bytesToRead) //throw FileError, ErrorFileLocked
{
    if (bytesToRead == 0) //ReadFile() with 0 bytes returns 0 => indistinguishable from end of file! => check!
        throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");
    assert(bytesToRead % getBlockSize() == 0);
    try
    {
        DWORD bytesRead = 0;
        if (!::ReadFile(getHandle(), buffer, static_cast<DWORD>(std::min<size_t>(bytesToRead, 0x8000'0000)), &bytesRead, nullptr))
        {
            const DWORD ec = ::GetLastError();
            if (ec == ERROR_HANDLE_EOF) //"synchronous ReadFile() at end of file returns TRUE and 0 bytes", but be lenient
                return 0;
            if (ec == ERROR_LOCK_VIOLATION) //another process holds a LockFile() range
                throw ErrorFileLocked(replaceCpy(_("Cannot read file %x."), L"%x", fmtPath(getFilePath())), formatSystemError("ReadFile", ec));
            throw SysError(formatSystemError("ReadFile", ec));
        }
        ASSERT_SYSERROR(bytesRead <= bytesToRead); //better safe than sorry
        return bytesRead; //"zero indicates end of file"
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot read file %x."), L"%x", fmtPath(getFilePath())), e.toString()); }
}

//----------------------------------------------------------------------------------------------------

namespace
{
FileBase::FileHandle openHandleForWrite(const Zstring& filePath) //throw FileError, ErrorTargetExisting
{
    try
    {
        //CREATE_NEW: fails if the file exists, like O_CREAT | O_EXCL; DELETE: ~FileOutputPlain() removes an unfinished file through the handle
        const HANDLE hFile = ::CreateFileW(toWinApiPath(filePath).c_str(),
                                           GENERIC_WRITE | DELETE,
                                           FILE_SHARE_DELETE,
                                           nullptr,
                                           CREATE_NEW,
                                           FILE_ATTRIBUTE_NORMAL,
                                           nullptr);
        if (hFile == INVALID_HANDLE_VALUE)
        {
            const DWORD ec = ::GetLastError(); //copy before making other system calls!
            std::wstring errorDescr = formatSystemError("CreateFile", ec);

            if (ec == ERROR_FILE_EXISTS || ec == ERROR_ALREADY_EXISTS)
                throw ErrorTargetExisting(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(filePath)), errorDescr);

            if (ec == ERROR_INVALID_NAME)
                for (const Zchar c : getItemName(filePath))
                    if (contains(fileNameForbiddenChars, c))
                    {
                        errorDescr += L' ' +  replaceCpy(_("Unsupported character %x"), L"%x", L"'" + utfTo<std::wstring>(c) + L"'");
                        break;
                    }
            throw SysError(errorDescr);
        }
        return hFile; //pass ownership
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(filePath)), e.toString()); }
}
}


FileOutputPlain::FileOutputPlain(const Zstring& filePath) :
    FileOutputPlain(openHandleForWrite(filePath), filePath) {} //throw FileError, ErrorTargetExisting


FileOutputPlain::FileOutputPlain(FileHandle handle, const Zstring& filePath) :
    FileBase(handle, filePath)
{
}


FileOutputPlain::~FileOutputPlain()
{
    if (getHandle() != invalidFileHandle) //not finalized => clean up garbage
        try
        {
            //like unlink() on an open file on Linux: deleted when the handle closes (needs the DELETE access the handle was opened with)
            FILE_DISPOSITION_INFO dispInfo = {};
            dispInfo.DeleteFile = TRUE;
            if (!::SetFileInformationByHandle(getHandle(), FileDispositionInfo, &dispInfo, sizeof(dispInfo)))
                THROW_LAST_SYS_ERROR("SetFileInformationByHandle(FileDispositionInfo)");
        }
        catch (const SysError& e)
        {
            logExtraError(replaceCpy(_("Cannot delete file %x."), L"%x", fmtPath(getFilePath())) + L"\n\n" + e.toString());
        }
}


void FileOutputPlain::reserveSpace(uint64_t expectedSize) //throw FileError
{
    /*  as on Linux and macOS: no preallocation. SetFileInformationByHandle(FileAllocationInfo) would avoid fragmentation, but
        "If you set the file allocation info [...] the file contents will be forced into nonresident data, even if it would have fit
        inside the MFT", and it costs a call per file for little gain on SSDs.  */
    (void)expectedSize;
}


//may return short! CONTRACT: bytesToWrite > 0
size_t FileOutputPlain::tryWrite(const void* buffer, size_t bytesToWrite) //throw FileError
{
    if (bytesToWrite == 0)
        throw std::logic_error(std::string(__FILE__) + '[' + numberTo<std::string>(__LINE__) + "] Contract violation!");
    assert(bytesToWrite % getBlockSize() == 0 || bytesToWrite < getBlockSize());
    try
    {
        DWORD bytesWritten = 0;
        if (!::WriteFile(getHandle(), buffer, static_cast<DWORD>(std::min<size_t>(bytesToWrite, 0x8000'0000)), &bytesWritten, nullptr))
            THROW_LAST_SYS_ERROR("WriteFile");

        if (bytesWritten == 0) //a successful write of nothing: never seen, but would loop forever => an error, like write() returning 0
            throw SysError(formatSystemError("WriteFile", ERROR_HANDLE_DISK_FULL));

        ASSERT_SYSERROR(bytesWritten <= bytesToWrite); //better safe than sorry
        return bytesWritten;
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(getFilePath())), e.toString()); }
}
#endif
