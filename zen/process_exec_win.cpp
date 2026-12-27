// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

//Windows implementation of zen/process_exec.h (Linux and macOS: process_exec.cpp)
#include "process_exec.h"
#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <thread>
#include "guid.h"
#include "file_access.h"
#include "build_info.h"

#if defined ZEN_WIN
#include "win.h"
#include <shellapi.h> //ShellExecuteExW
#include <shlobj.h>   //SHOpenFolderAndSelectItems

using namespace zen;


std::unique_lock<std::mutex> zen::lockFdInheritance()
{
    static constinit std::mutex handleInheritanceMutex; //trivially destructible: no shutdown order issue
    return std::unique_lock(handleInheritanceMutex);
}


namespace
{
/*  Programs with main(char**) get their command line in the ANSI code page, and Windows replaces characters it can't hold by similar ones
    ("best fit"), before the program's C runtime looks for quotes and backslashes. In 1252: U+FF02, U+02BA, U+030E, U+2033... => "
    and U+FF3C, U+2216 => \. A quote ends the argument; a backslash does as well if it comes to stand before one of our own quotes: the
    rest of the name, or the next argument, becomes options of its own. (cmd.exe works with UTF-16: no command can run this way.)
    In East Asian code pages there is no such quote, but U+00A5 (932) and U+20A9 (949) are backslashes.  */
void checkAnsiBestFit(const Zstring& arg) //throw SysError
{
    bool backslashBestFit = false; //a character that only becomes a backslash is part of the current run of backslashes

    auto checkBackslash = [&] //the run is followed by a quote that escapeCommandArg() inserts
    {
        if (backslashBestFit)
            throw SysError(L"The name contains a character that some programs read as a backslash before a quotation mark, and cannot be passed to a Windows command safely: " + utfTo<std::wstring>(arg));
    };

    for (const wchar_t c : utfTo<std::wstring>(arg))
    {
        char ansi[8] = {}; //0 for characters of several bytes, ? for halves of surrogate pairs: neither a quote nor a backslash
        if (c < 0x80)
            ansi[0] = static_cast<char>(c);
        else if (::WideCharToMultiByte(CP_ACP, 0 /*best fit*/, &c, 1, ansi, static_cast<int>(sizeof(ansi)), nullptr, nullptr) != 1)
            ansi[0] = 0;

        if (ansi[0] == '"')
            throw SysError(L"The name contains a quotation mark (\"), or a character that some programs read as one, and cannot be passed to a Windows command safely: " + utfTo<std::wstring>(arg));

        if (ansi[0] == '\\')
            backslashBestFit = backslashBestFit || c != L'\\';
        else
        {
            if (c == L'%') //gets a quote before it
                checkBackslash(); //throw SysError
            backslashBestFit = false;
        }
    }
    checkBackslash(); //throw SysError
}
}


Zstring zen::escapeCommandArg(const Zstring& arg) //throw SysError
{
    /*  One argument, to be put as is (outside of any quotes) into a command line for consoleExecute(). It has to arrive byte for byte
        after two or three parsers: cmd.exe (/d /v:off /s /c), cmd.exe again if the command is a .cmd/.bat file that passes %* on (many
        tools are: "code" is code.cmd), and the program's C runtime:
        - C runtime (CommandLineToArgvW()): quoted pieces next to each other make one argument; backslashes before a quote are doubled
          https://learn.microsoft.com/en-us/cpp/c-language/parsing-c-command-line-arguments
        - cmd.exe toggles its quoted state at every quote. Inside & | < > ( ) ^ and blanks are literal, and so is ! (/v:off). It expands
          %NAME%, %NAME:a=b% and %NAME:~0,1% first, before it looks at quotes and carets: neither protects a %.

        => the argument in quotes, and each % taken out of them as "^%": cmd.exe drops the caret, and the variable name it looks for
           always starts with the quote that follows the %, so no variable is ever found (a command line, unlike a batch file, keeps the
           text then). Quotes stay balanced for every parser; what a batch file gets for %* is not expanded again.

        An argument with a quotation mark is refused: cmd.exe knows no \", so the quote ends its quoted state and the rest of the name is
        a command. Carets instead of the quoted state don't help: %CMDCMDLINE:x=% changes them, and a .cmd file parses the argument
        once more after they are gone ("BatBadBut"). Windows names can't contain a quotation mark, only names on SFTP, FTP or Google Drive
        and in ZIP archives. Characters that a program may see as a quotation mark are refused, too: checkAnsiBestFit().

        Not covered:
        - quotes around the result: they end its quoted state, and & in the name becomes a command => expandCommandTemplate()
          (FreeFileSync/Source/command_template_win.h) refuses a macro inside of other quotes
        - batch files that parse their arguments again on their own: "call other.cmd %*" expands % and doubles ^ once more, so such names
          arrive changed or the call does nothing (cmd.exe doesn't run a CALL with & or | outside of quotes, and ignores < and >)
        - batch files that use an argument without quotes (echo %~1, set x=%~1), or in a command line that is parsed again (cmd /c ... %*), or
          with delayed expansion: a name with & or ! can still become a command there. "%~1" is fine
        - line breaks and NUL, which end a command for cmd.exe: refused by consoleExecute()                                         */
    checkAnsiBestFit(arg); //throw SysError; includes " itself

    //nothing to protect: only characters known to have no meaning for cmd.exe (quotes never hurt). Not "C:\\": a batch file's "%~1" would end with \"
    if (!arg.empty() && !endsWith(arg, '\\') && std::all_of(arg.begin(), arg.end(), [](const char c) { return isAsciiAlpha(c) || isDigit(c) || contains("\\:._-", c); }))
        return arg;

    Zstring output = Zstr("\"");
    size_t backslashes = 0;
    auto doubleBackslashes = [&] { for (size_t i = 0; i < backslashes; ++i) output += '\\'; }; //before a closing quote

    for (const char c : arg)
        if (c == '%')
        {
            doubleBackslashes();
            output += Zstr("\"^%\"");
            backslashes = 0;
        }
        else
        {
            backslashes = c == '\\' ? backslashes + 1 : 0;
            output += c;
        }
    doubleBackslashes();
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


namespace
{
void shellExecuteImpl(const std::wstring& target, bool byItemId) //throw SysError
{
    SHELLEXECUTEINFOW execInfo = {};
    execInfo.cbSize = sizeof(execInfo);
    execInfo.fMask  = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI; //SEE_MASK_NOASYNC: needed by a thread that ends soon; no error dialogs
    execInfo.lpVerb = nullptr; //the default verb ("open" if there is no other)
    execInfo.nShow  = SW_SHOWNORMAL;

    PIDLIST_ABSOLUTE itemId = nullptr;
    ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(itemId));
    if (byItemId)
    {
        if (const HRESULT hr = ::SHParseDisplayName(target.c_str(), nullptr /*pbc*/, &itemId, 0 /*sfgaoIn*/, nullptr); //takes no "\\?\"
            FAILED(hr))
            throw SysError(formatHResult("SHParseDisplayName", hr));
        execInfo.fMask |= SEE_MASK_IDLIST;
        execInfo.lpIDList = itemId;
    }
    else
        execInfo.lpFile = target.c_str();

    if (!::ShellExecuteExW(&execInfo))
        THROW_LAST_SYS_ERROR("ShellExecuteEx");
}


void shellExecute(const std::wstring& target, bool byItemId) //throw SysError
{
    /*  On a thread of its own: for a file type without program, ShellExecuteEx() may return only after the user has answered "How do you want to open
        this file?" (always with SEE_MASK_NOASYNC, sometimes without), and our window would be frozen until then                           */
    auto promise = std::make_shared<std::promise<std::optional<SysError>>>();
    std::future<std::optional<SysError>> result = promise->get_future();

    std::thread([target, byItemId, promise]
    {
        const HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        ZEN_ON_SCOPE_EXIT(if (SUCCEEDED(hrInit)) ::CoUninitialize());
        try
        {
            shellExecuteImpl(target, byItemId); //throw SysError
            promise->set_value(std::nullopt);
        }
        catch (const SysError& e) { promise->set_value(e); }
    }).detach();

    if (result.wait_for(std::chrono::seconds(2)) == std::future_status::ready) //else: no error so far => probably fine
        if (const std::optional<SysError> error = result.get())
            throw *error;
}
}


void zen::openWithDefaultApp(const Zstring& itemPath) //throw FileError
{
    try
    {
        /*  the program registered for the file type, or File Explorer for a folder
            By item ID, not by path: for a path without extension ("C:\backup\Photos") the shell tries extensions first and would start a
            program "Photos.exe" next to the folder "Photos", e.g. one that came from a server                                  */
        shellExecute(utfTo<std::wstring>(itemPath), true /*byItemId*/); //throw SysError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}


void zen::openUrl(const Zstring& url) //throw FileError
{
    try
    {
        //never a file: that is openWithDefaultApp()
        const Zstring scheme = beforeFirst(url, "://", IfNotFoundReturn::none);
        if (scheme.size() < 2 /*no drive letter*/ || !std::all_of(scheme.begin(), scheme.end(), [](const char c) { return isAsciiAlpha(c); }))
            throw SysError(L"Not a URL.");
        if (std::any_of(url.begin(), url.end(), [](const char c) { return static_cast<unsigned char>(c) < 0x20; }))
            throw SysError(L"The URL contains a control character.");

        //a quotation mark would become part of the command line of the registered program
        shellExecute(utfTo<std::wstring>(replaceCpy(url, '"', "%22")), false /*byItemId*/); //throw SysError
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(url)), e.toString()); }
}


void zen::setMarkOfTheWeb(const Zstring& filePath) //throw FileError
{
    WIN32_FILE_ATTRIBUTE_DATA fileInfo = {};
    const bool haveFileInfo = ::GetFileAttributesExW(toWinApiPath(filePath).c_str(), GetFileExInfoStandard, &fileInfo);

    const HANDLE hStream = ::CreateFileW((toWinApiPath(filePath) + L":Zone.Identifier").c_str(), GENERIC_WRITE, 0 /*dwShareMode*/, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hStream == INVALID_HANDLE_VALUE)
    {
        const DWORD ec = ::GetLastError();
        if (ec == ERROR_INVALID_NAME || ec == ERROR_INVALID_PARAMETER) //FAT: no alternate data streams
            return;
        throw FileError(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(filePath)), formatSystemError("CreateFile(Zone.Identifier)", ec));
    }
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hStream));

    if (haveFileInfo) //the file keeps its time, e.g. for a diff tool: writes through this handle don't change it any more
        ::SetFileTime(hStream, nullptr, nullptr, &fileInfo.ftLastWriteTime);

    const std::string content = "[ZoneTransfer]\r\nZoneId=3\r\n"; //3: Internet
    DWORD bytesWritten = 0;
    if (!::WriteFile(hStream, content.data(), static_cast<DWORD>(content.size()), &bytesWritten, nullptr) || bytesWritten != content.size())
        THROW_LAST_FILE_ERROR(replaceCpy(_("Cannot write file %x."), L"%x", fmtPath(filePath)), "WriteFile(Zone.Identifier)");
}


bool zen::writeToRedirectedStdErr(const std::string& text)
{
    /*  Windows may give a GUI program the bare numbers of its parent's handles without the handles: such a number is invalid here, or one of
        our own handles. An inherited handle has the inherit flag, which our own ones don't have                                     */
    const HANDLE hStdErr = ::GetStdHandle(STD_ERROR_HANDLE);
    DWORD flags = 0;
    if (!hStdErr || hStdErr == INVALID_HANDLE_VALUE || !::GetHandleInformation(hStdErr, &flags) || (flags & HANDLE_FLAG_INHERIT) == 0)
        return false;

    if (const DWORD type = ::GetFileType(hStdErr);
        type != FILE_TYPE_DISK && type != FILE_TYPE_PIPE)
        return false; //e.g. NUL, or a console: takes another encoding

    DWORD bytesWritten = 0;
    return ::WriteFile(hStdErr, text.data(), static_cast<DWORD>(text.size()), &bytesWritten, nullptr) && bytesWritten == text.size();
}


void zen::startProcess(const Zstring& exePath, const std::vector<Zstring>& args) //throw SysError
{
    //only the program's C runtime parses this command line: https://learn.microsoft.com/en-us/cpp/c-language/parsing-c-command-line-arguments
    auto quoteArg = [](const Zstring& arg)
    {
        Zstring output = Zstr("\"");
        size_t backslashes = 0;
        for (const char c : arg)
        {
            if (c == '\\')
                ++backslashes;
            else
            {
                if (c == '"') //double the backslashes before it, and one more to escape the quote
                    output += Zstring(backslashes + 1, '\\');
                backslashes = 0;
            }
            output += c;
        }
        return output + Zstring(backslashes, '\\') + '"';
    };

    std::wstring cmdLineW = utfTo<std::wstring>(quoteArg(exePath)); //argv[0]; CreateProcessW() may modify the buffer
    for (const Zstring& arg : args)
    {
        if (contains(arg, '\0'))
            throw SysError(formatSystemError("startProcess", L"", L"Null character in argument."));
        cmdLineW += L' ' + utfTo<std::wstring>(quoteArg(arg));
    }

    STARTUPINFOW startupInfo = {};
    startupInfo.cb = sizeof(startupInfo);
    PROCESS_INFORMATION procInfo = {};
    if (!::CreateProcessW(utfTo<std::wstring>(exePath).c_str(), //lpApplicationName: never searched for
                          cmdLineW.data(),                      //lpCommandLine
                          nullptr,                              //lpProcessAttributes
                          nullptr,                              //lpThreadAttributes
                          FALSE,                                //bInheritHandles
                          CREATE_UNICODE_ENVIRONMENT,           //dwCreationFlags
                          nullptr,                              //lpEnvironment: ours
                          nullptr,                              //lpCurrentDirectory: ours
                          &startupInfo,                         //lpStartupInfo
                          &procInfo))                           //lpProcessInformation
        THROW_LAST_SYS_ERROR("CreateProcess");
    ::CloseHandle(procInfo.hThread);
    ::CloseHandle(procInfo.hProcess);
}


void zen::showInFileManager(const Zstring& itemPath) //throw FileError
{
    try
    {
        //wxWidgets has initialized COM for the main thread already (S_FALSE)
        const HRESULT hrInit = ::CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        ZEN_ON_SCOPE_EXIT(if (SUCCEEDED(hrInit)) ::CoUninitialize());

        PIDLIST_ABSOLUTE itemId = nullptr;
        if (const HRESULT hr = ::SHParseDisplayName(utfTo<std::wstring>(itemPath).c_str(), nullptr /*pbc*/, &itemId, 0 /*sfgaoIn*/, nullptr); //takes no "\\?\"
            FAILED(hr))
            throw SysError(formatHResult("SHParseDisplayName", hr));
        ZEN_ON_SCOPE_EXIT(::CoTaskMemFree(itemId));

        if (const HRESULT hr = ::SHOpenFolderAndSelectItems(itemId, 0 /*cidl: none => itemId is the item to select*/, nullptr, 0);
            FAILED(hr))
            throw SysError(formatHResult("SHOpenFolderAndSelectItems", hr));
    }
    catch (const SysError& e) { throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(itemPath)), e.toString()); }
}
#endif
