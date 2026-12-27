// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

/*  FreeFileSync.exe and RealTimeSync.exe in the top folder of the Windows package (the layout of the official one): start Bin\<name>_x64.exe
    - with the same command line, current folder, window state and redirected input and output
    - wait for it and return its exit code: Task Scheduler and batch files see the result of a batch job
    Nothing else, and no code of the apps. LAUNCHED_APP (makefile): the file name in the Bin folder                                      */
#include <string>
#include <windows.h> //not zen/win.h: no code of the apps here; the makefile sets the same target flags


namespace
{
constexpr int EXIT_CODE_LAUNCH_FAILED = 4; //FfsExitCode::exception


std::wstring getOwnFolder() //with trailing backslash; empty on error
{
    std::wstring path(32'768, L'\0'); //the longest path there is
    path.resize(::GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size())));
    return path.substr(0, path.rfind(L'\\') + 1);
}


std::wstring getArguments() //as they are, without the program: with the leading blank
{
    const std::wstring cmdLine = ::GetCommandLineW();
    bool insideQuotes = false; //the rule of the C runtime for the first argument: no escaped quotation marks
    for (size_t pos = 0; pos < cmdLine.size(); ++pos)
        if (cmdLine[pos] == L'"')
            insideQuotes = !insideQuotes;
        else if (!insideQuotes && (cmdLine[pos] == L' ' || cmdLine[pos] == L'\t'))
            return cmdLine.substr(pos);
    return {};
}


int showError(const std::wstring& msg)
{
    USEROBJECTFLAGS flags = {}; //nobody can close a message box in the invisible session of a scheduled task: it would hang forever
    if (::GetUserObjectInformationW(::GetProcessWindowStation(), UOI_FLAGS, &flags, sizeof(flags), nullptr) && (flags.dwFlags & WSF_VISIBLE) != 0)
        ::MessageBoxW(nullptr, msg.c_str(), LAUNCHED_APP, MB_OK | MB_ICONERROR | MB_SETFOREGROUND);
    return EXIT_CODE_LAUNCH_FAILED;
}
}


int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int)
{
    const std::wstring ownFolder = getOwnFolder();
    if (ownFolder.empty()) //don't look for "Bin" in the current folder: anybody's program could be there
        return showError(L"Cannot find the folder of this program.\n\nError code " + std::to_wstring(::GetLastError()));

    const std::wstring exePath = ownFolder + L"Bin\\" LAUNCHED_APP;
    std::wstring cmdLine = L'"' + exePath + L'"' + getArguments();

    STARTUPINFOW startupInfo = {};
    ::GetStartupInfoW(&startupInfo); //window state of a shortcut, redirected input and output
    startupInfo.lpReserved = nullptr;
    startupInfo.cbReserved2 = 0;
    startupInfo.lpReserved2 = nullptr;

    PROCESS_INFORMATION process = {};
    if (!::CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, TRUE /*bInheritHandles*/, 0, nullptr, nullptr, &startupInfo, &process))
        return showError(L"Cannot start " + exePath + L"\n\nError code " + std::to_wstring(::GetLastError()));
    ::CloseHandle(process.hThread);

    DWORD exitCode = EXIT_CODE_LAUNCH_FAILED;
    if (::WaitForSingleObject(process.hProcess, INFINITE) == WAIT_OBJECT_0)
        ::GetExitCodeProcess(process.hProcess, &exitCode);
    ::CloseHandle(process.hProcess);
    return static_cast<int>(exitCode);
}
