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


Zstring zen::escapeCommandArg(const Zstring& arg)
{
    /*  one argument for the command line that consoleExecute() hands to cmd.exe:
        - quoted if it has blanks or characters cmd.exe gives a meaning (& | < > ^ ( ) ;): inside quotes cmd.exe takes them literally
        - quotes are escaped as \" and backslashes before a quote are doubled, the rules of CommandLineToArgvW() and the C runtime
          https://learn.microsoft.com/en-us/cpp/c-language/parsing-c-command-line-arguments
        - %VAR% is expanded by cmd.exe even inside quotes and can't be escaped there: FreeFileSync's own commands use it on purpose  */
    if (!arg.empty() && std::none_of(arg.begin(), arg.end(), [](const char c) { return contains(" \t\"&|<>^();,=", c); }))
        return arg;

    Zstring output = Zstr("\"");
    size_t backslashes = 0;
    for (const char c : arg)
    {
        if (c == '\\')
            ++backslashes;
        else
        {
            if (c == '"')
                for (size_t i = 0; i < backslashes + 1; ++i) //double the backslashes before a quote, and escape the quote
                    output += '\\';
            backslashes = 0;
        }
        output += c;
    }
    for (size_t i = 0; i < backslashes; ++i) //backslashes before the closing quote are doubled
        output += '\\';
    output += '"';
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
    /*  cmd.exe /d /s /c "<command line>": /d no AutoRun commands from the registry, /s: the quotes around the command line are removed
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

    std::wstring cmdLineW = L"\"" + cmdExePath + L"\" /d /s /c \"" + utfTo<std::wstring>(cmdLine) + L'"'; //CreateProcessW() may modify it

    Zstring tempFilePath;
    try { tempFilePath = appendPath(getTempFolderPath(), Zstr("FFS-") + utfTo<Zstring>(formatAsHexString(generateGUID()))); /*throw FileError*/ }
    catch (const FileError& e) { throw SysError(replaceCpy(e.toString(), L"\n\n", L'\n')); }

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
