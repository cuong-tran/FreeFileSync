// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of zen/process_exec.h (Linux and macOS: process_exec.cpp)
#include "process_exec.h"
#include "guid.h"
#include "file_access.h"
#include "build_info.h"

#if defined ZEN_WIN
#include "win.h"
#include <shellapi.h> //ShellExecuteExW

using namespace zen;


std::unique_lock<std::mutex> zen::lockFdInheritance()
{
    static constinit std::mutex handleInheritanceMutex; //trivially destructible: no shutdown order issue
    return std::unique_lock(handleInheritanceMutex);
}


Zstring zen::escapeCommandArg(const Zstring& arg)
{
    /*  An argument passes two parsers: consoleExecute() hands the command line to cmd.exe (/d /v:off /s /c), which starts the program,
        and the program's C runtime (or CommandLineToArgvW()) splits what it gets into arguments. It must arrive byte for byte:
        - argv layer: the argument in quotes, quotes inside as \", backslashes before a quote and before the closing quote doubled;
          quoted pieces next to each other make one argument
          https://learn.microsoft.com/en-us/cpp/c-language/parsing-c-command-line-arguments
        - cmd.exe layer: cmd.exe toggles its quoted state at every quote (it knows no \") and expands %VAR% everywhere, also inside
          quotes. Inside its quoted state & | < > ( ) ^ and blanks are literal, and ! is too (delayed expansion is off: /v:off).
          https://learn.microsoft.com/en-us/archive/blogs/twistylittlepassagesallalike/everyone-quotes-command-line-arguments-the-wrong-way
        So:
        1. no ": in quotes, so cmd.exe is in its quoted state; each % is taken out of the quotes as "^%" (cmd.exe drops the caret, and
           %"...^% would name a variable with a quote and a caret, which doesn't exist: nothing expands). This is the form a program
           path needs: cmd.exe finds a program in a folder with blanks only by a quoted name.
        2. with " (never part of a Windows path, but of names on SFTP, FTP and Google Drive): quoted for argv, then ^ before every
           character cmd.exe gives a meaning, the argument's own quotes included. cmd.exe then never enters its quoted state for this
           argument and removes every caret; ^%PATH^% names the variable "PATH^", which doesn't exist.
        Line breaks and NUL can't pass cmd.exe at all (it ends the command there): consoleExecute() rejects them with SysError.
        Callers must not put quotes around the result (FreeFileSync removes them from its macros: main_dlg.cpp).  */
    if (!arg.empty() && std::none_of(arg.begin(), arg.end(), [](const char c) { return contains(" \t\"%&|<>^()!;,=", c); }))
        return arg;

    auto appendBackslashes = [](Zstring& str, size_t count) { for (size_t i = 0; i < count; ++i) str += '\\'; };

    if (!contains(arg, '"')) //case 1
    {
        Zstring output = Zstr("\"");
        size_t backslashes = 0;
        for (const char c : arg)
        {
            if (c == '%')
            {
                appendBackslashes(output, backslashes); //backslashes before a closing quote are doubled
                output += Zstr("\"^%\"");
                backslashes = 0;
                continue;
            }
            backslashes = c == '\\' ? backslashes + 1 : 0;
            output += c;
        }
        appendBackslashes(output, backslashes);
        output += '"';
        return output;
    }

    Zstring quoted = Zstr("\""); //case 2
    size_t backslashes = 0;
    for (const char c : arg)
    {
        if (c == '"')
            appendBackslashes(quoted, backslashes + 1); //double the backslashes before a quote, and escape the quote
        backslashes = c == '\\' ? backslashes + 1 : 0;
        quoted += c;
    }
    appendBackslashes(quoted, backslashes); //backslashes before the closing quote are doubled
    quoted += '"';

    Zstring output;
    for (const char c : quoted)
    {
        if (contains("()%!^\"<>&|", c))
            output += '^';
        output += c;
    }
    return output;
}


namespace
{
//console programs write in the OEM code page (e.g. 437, 850), unless they switch to UTF-8 themselves => UTF-8
Zstring decodeConsoleOutput(const std::string& output)
{
    if (output.empty())
        return {};
    if (isValidUtf(output) && std::any_of(output.begin(), output.end(), [](const char c) { return static_cast<unsigned char>(c) >= 0x80; }))
        return copyStringTo<Zstring>(output); //UTF-8 already (e.g. a program that called SetConsoleOutputCP(CP_UTF8))

    const UINT codePage = ::GetOEMCP();
    const int charCount = ::MultiByteToWideChar(codePage, 0, output.data(), static_cast<int>(output.size()), nullptr, 0);
    if (charCount <= 0)
        return copyStringTo<Zstring>(output);
    std::wstring outputW(charCount, L'\0');
    ::MultiByteToWideChar(codePage, 0, output.data(), static_cast<int>(output.size()), outputW.data(), charCount);
    return utfTo<Zstring>(outputW);
}
}


std::pair<int /*exit code*/, Zstring> zen::consoleExecute(const Zstring& cmdLine, std::optional<int> timeoutMs) //throw SysError, SysErrorTimeOut
{
    /*  cmd.exe /d /v:off /s /c "<command line>": /d no AutoRun commands from the registry, /v:off no !VAR! expansion (escapeCommandArg()),
        /s: the quotes around the command line are removed
        as they are, whatever is inside. cmd.exe from the system folder, never one in the current folder.

        Output: STDOUT and STDERR go to a temporary file the child inherits, not to a pipe: a pipe would need a reader while waiting
        (the child blocks once the pipe's buffer is full), and after a time out the child keeps running with nobody reading.
        The file is deleted when the last handle (the child's, after a time out) is closed (FILE_FLAG_DELETE_ON_CLOSE).        */
    std::wstring systemDir(MAX_PATH, L'\0');
    const UINT sysDirLen = ::GetSystemDirectoryW(systemDir.data(), static_cast<UINT>(systemDir.size()));
    if (sysDirLen == 0 || sysDirLen >= systemDir.size())
        THROW_LAST_SYS_ERROR("GetSystemDirectory");
    systemDir.resize(sysDirLen);
    const std::wstring cmdExePath = systemDir + L"\\cmd.exe";

    //cmd.exe ends a command at a line break, and nothing can escape one (see escapeCommandArg()): fail instead of running a cut command
    if (std::any_of(cmdLine.begin(), cmdLine.end(), [](const char c) { return c == '\n' || c == '\r' || c == '\0'; }))
        throw SysError(formatSystemError("consoleExecute", L"", L"The command line contains a line break, which cmd.exe cannot pass on."));

    //  /v:off: no delayed expansion of !VAR!, whatever the registry says (escapeCommandArg() relies on it)
    std::wstring cmdLineW = L"\"" + cmdExePath + L"\" /d /v:off /s /c \"" + utfTo<std::wstring>(cmdLine) + L'"'; //CreateProcessW() may modify it

    Zstring tempFilePath;
    try { tempFilePath = appendPath(getTempFolderPath(), Zstr("FFS-") + utfTo<Zstring>(formatAsHexString(generateGUID()))); /*throw FileError*/ }
    catch (const FileError& e) { throw SysError(replaceCpy(e.toString(), L"\n\n", L'\n')); }

    //from the first inheritable handle until CreateProcess() returns: no other child may inherit these handles (see lockFdInheritance())
    std::unique_lock inheritanceLock = lockFdInheritance();

    SECURITY_ATTRIBUTES secAttr = {};
    secAttr.nLength = sizeof(secAttr);
    secAttr.bInheritHandle = TRUE; //the child writes through this handle

    const HANDLE hTempFile = ::CreateFileW(toWinApiPath(tempFilePath).c_str(),
                                           GENERIC_READ | GENERIC_WRITE,
                                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                                           &secAttr,
                                           CREATE_NEW,
                                           FILE_ATTRIBUTE_TEMPORARY | FILE_FLAG_DELETE_ON_CLOSE,
                                           nullptr);
    if (hTempFile == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile(" + utfTo<std::string>(tempFilePath) + ')');
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hTempFile));

    const HANDLE hNul = ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &secAttr, OPEN_EXISTING, 0, nullptr);
    if (hNul == INVALID_HANDLE_VALUE)
        THROW_LAST_SYS_ERROR("CreateFile(NUL)");
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hNul));

    //inherit exactly these two handles, not every inheritable one this process happens to have (another thread's)
    HANDLE inheritedHandles[] = {hTempFile, hNul};
    SIZE_T attrListSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrListSize);
    std::vector<std::byte> attrListBuf(attrListSize);
    auto attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrListBuf.data());
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrListSize))
        THROW_LAST_SYS_ERROR("InitializeProcThreadAttributeList");
    ZEN_ON_SCOPE_EXIT(::DeleteProcThreadAttributeList(attrList));
    if (!::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, inheritedHandles, sizeof(inheritedHandles), nullptr, nullptr))
        THROW_LAST_SYS_ERROR("UpdateProcThreadAttribute(PROC_THREAD_ATTRIBUTE_HANDLE_LIST)");

    STARTUPINFOEXW startupInfo = {};
    startupInfo.StartupInfo.cb = sizeof(startupInfo);
    startupInfo.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    startupInfo.StartupInfo.hStdInput  = hNul;
    startupInfo.StartupInfo.hStdOutput = hTempFile;
    startupInfo.StartupInfo.hStdError  = hTempFile;
    startupInfo.lpAttributeList = attrList;

    PROCESS_INFORMATION procInfo = {};
    if (!::CreateProcessW(cmdExePath.c_str(),           //lpApplicationName
                          cmdLineW.data(),              //lpCommandLine
                          nullptr,                      //lpProcessAttributes
                          nullptr,                      //lpThreadAttributes
                          TRUE,                         //bInheritHandles: the ones in PROC_THREAD_ATTRIBUTE_HANDLE_LIST
                          CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT | CREATE_UNICODE_ENVIRONMENT, //dwCreationFlags
                          nullptr,                      //lpEnvironment: ours
                          nullptr,                      //lpCurrentDirectory: ours
                          &startupInfo.StartupInfo,     //lpStartupInfo
                          &procInfo))                   //lpProcessInformation
        THROW_LAST_SYS_ERROR("CreateProcess");
    //the child has its copies: ours stay open while we wait, so they must not be inheritable any more when the lock is released
    ::SetHandleInformation(hTempFile, HANDLE_FLAG_INHERIT, 0);
    ::SetHandleInformation(hNul,      HANDLE_FLAG_INHERIT, 0);
    inheritanceLock.unlock();
    ZEN_ON_SCOPE_EXIT(::CloseHandle(procInfo.hThread));
    ZEN_ON_SCOPE_EXIT(::CloseHandle(procInfo.hProcess));

    const DWORD waitRv = ::WaitForSingleObject(procInfo.hProcess, timeoutMs ? static_cast<DWORD>(std::max(*timeoutMs, 0)) : INFINITE);
    if (waitRv == WAIT_TIMEOUT) //the child keeps running, as on Linux and macOS
    {
        if (*timeoutMs == 0) //"0": don't wait for the result (openWithDefaultApp() on Linux)
            throw SysErrorTimeOut(L"");
        throw SysErrorTimeOut(_P("Operation timed out after 1 second.", "Operation timed out after %x seconds.", *timeoutMs / 1000));
    }
    if (waitRv != WAIT_OBJECT_0)
        THROW_LAST_SYS_ERROR("WaitForSingleObject");

    DWORD exitCode = 0;
    if (!::GetExitCodeProcess(procInfo.hProcess, &exitCode))
        THROW_LAST_SYS_ERROR("GetExitCodeProcess");

    //read the output back: through our handle, which shares the child's file position => rewind first
    LARGE_INTEGER fileStart = {};
    if (!::SetFilePointerEx(hTempFile, fileStart, nullptr, FILE_BEGIN))
        THROW_LAST_SYS_ERROR("SetFilePointerEx");

    std::string output;
    for (;;)
    {
        char buf[64 * 1024];
        DWORD bytesRead = 0;
        if (!::ReadFile(hTempFile, buf, sizeof(buf), &bytesRead, nullptr))
            THROW_LAST_SYS_ERROR("ReadFile");
        if (bytesRead == 0)
            break;
        output.append(buf, bytesRead);
    }

    //cmd.exe returns exit code 1 if the command is not found (instead of throwing SysError, see process_exec.h); exit codes are
    //unsigned on Windows: an NTSTATUS such as 0xC0000005 (access violation) becomes a negative int
    return {static_cast<int>(exitCode), decodeConsoleOutput(output)};
}


void zen::openWithDefaultApp(const Zstring& itemPath) //throw FileError
{
    try
    {
        //the program registered for the file type, or File Explorer for a folder; no "\\?\" path: the shell doesn't take them
        const std::wstring itemPathW = utfTo<std::wstring>(itemPath);

        SHELLEXECUTEINFOW execInfo = {};
        execInfo.cbSize = sizeof(execInfo);
        execInfo.fMask  = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI; //SEE_MASK_NOASYNC: we may return before an asynchronous DDE call ends; no error dialogs
        execInfo.lpVerb = nullptr; //the default verb ("open" if there is no other)
        execInfo.lpFile = itemPathW.c_str();
        execInfo.nShow  = SW_SHOWNORMAL;

        if (!::ShellExecuteExW(&execInfo))
            THROW_LAST_SYS_ERROR("ShellExecuteEx");
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}
#endif
