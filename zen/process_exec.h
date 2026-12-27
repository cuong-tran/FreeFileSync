// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <vector>
#include "file_error.h"
#if defined ZEN_MAC || defined ZEN_WIN
    #include <mutex>
#endif

namespace zen
{
Zstring escapeCommandArg(const Zstring& arg); //throw SysError (Windows only: quotation marks and look-alikes can't be passed on safely; Linux/macOS: noexcept)
//put the result into the command line as is: never inside other quotes


DEFINE_NEW_SYS_ERROR(SysErrorTimeOut)
[[nodiscard]] std::pair<int /*exit code*/, Zstring> consoleExecute(const Zstring& cmdLine, std::optional<int> timeoutMs); //throw SysError, SysErrorTimeOut
/* Windows: - cmd.exe returns exit code 1 if file not found (instead of throwing SysError) => nodiscard!
            - handles elevation when CreateProcess() would fail with ERROR_ELEVATION_REQUIRED!
            - no support for UNC path and Unicode on Win7; apparently no issue on Win10!
   Linux/macOS: SysErrorTimeOut leaves zombie process behind if timeoutMs is used             */

void openWithDefaultApp(const Zstring& itemPath); //throw FileError; an existing file or folder
void openUrl(const Zstring& url); //throw FileError; "https://...", also "sftp://..." if a program is registered for it

#if defined ZEN_WIN
//marks a file as downloaded (Mark of the Web, stream "Zone.Identifier"): Windows warns before it runs such a program (SmartScreen)
void setMarkOfTheWeb(const Zstring& filePath); //throw FileError

//GUI program: writes to stderr if the caller has redirected it into a file or pipe, e.g. RealTimeSync through cmd.exe; false: nobody would see the text
bool writeToRedirectedStdErr(const std::string& text);

//starts a program without cmd.exe (e.g. FreeFileSync itself, to restart it) and doesn't wait for it; the arguments arrive as they are
void startProcess(const Zstring& exePath, const std::vector<Zstring>& args); //throw SysError

//opens the parent folder in File Explorer and selects the item. No command line: names with a comma, % or & are no problem, unlike for "explorer /select,"
void showInFileManager(const Zstring& itemPath); //throw FileError
#endif

#if defined ZEN_MAC
/*  macOS has no pipe2(), SOCK_CLOEXEC or accept4(): a file descriptor created without an atomic close-on-exec flag leaks into a
    child process that another thread forks before FD_CLOEXEC is set. Hold this lock from creating such a descriptor until
    FD_CLOEXEC is set: consoleExecute() holds it from creating its pipe until fork() returns. Not covered: forks outside zen.  */
[[nodiscard]] std::unique_lock<std::mutex> lockFdInheritance();
#elif defined ZEN_WIN
/*  Windows, the same problem with handles: an inheritable handle leaks into every child that another thread starts with
    CreateProcess(bInheritHandles = TRUE) and no PROC_THREAD_ATTRIBUTE_HANDLE_LIST (e.g. wxExecute()). Hold this lock from creating
    an inheritable handle until the CreateProcess() that hands it on returns, and around every CreateProcess() that inherits handles
    without a handle list: consoleExecute() does. Not covered: processes started outside zen.  */
[[nodiscard]] std::unique_lock<std::mutex> lockFdInheritance();
#endif
}
