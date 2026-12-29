// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "shutdown.h"
#include "thread.h"
#include "file_error.h"
#include "build_info.h"
    #include <zen/process_exec.h>
#if defined ZEN_WIN
    #include "win.h"
    #include <powrprof.h> //SetSuspendState
#endif


using namespace zen;


#if defined ZEN_WIN
zen::impl::PrivilegeGuard::PrivilegeGuard(const wchar_t* privilegeName) //throw SysError
{
    HANDLE token = nullptr;
    if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token))
        THROW_LAST_SYS_ERROR("OpenProcessToken");
    ZEN_ON_SCOPE_FAIL(::CloseHandle(token));

    TOKEN_PRIVILEGES enable = {};
    enable.PrivilegeCount = 1;
    enable.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    if (!::LookupPrivilegeValueW(nullptr, privilegeName, &enable.Privileges[0].Luid))
        THROW_LAST_SYS_ERROR("LookupPrivilegeValue");

    TOKEN_PRIVILEGES previous = {};
    DWORD previousSize = sizeof(previous);
    if (!::AdjustTokenPrivileges(token, FALSE /*DisableAllPrivileges*/, &enable, sizeof(previous), &previous, &previousSize))
        THROW_LAST_SYS_ERROR("AdjustTokenPrivileges");
    //"succeeds" also if the user doesn't have the privilege:
    if (const DWORD ec = ::GetLastError();
        ec != ERROR_SUCCESS) //ERROR_NOT_ALL_ASSIGNED
        throw SysError(formatSystemError("AdjustTokenPrivileges", ec));

    token_ = token;
    if (previous.PrivilegeCount == 1) //0: was enabled already
    {
        luidLow_            = previous.Privileges[0].Luid.LowPart;
        luidHigh_           = previous.Privileges[0].Luid.HighPart;
        previousAttributes_ = previous.Privileges[0].Attributes;
        restore_ = true;
    }
}


zen::impl::PrivilegeGuard::~PrivilegeGuard()
{
    if (restore_)
    {
        TOKEN_PRIVILEGES previous = {};
        previous.PrivilegeCount = 1;
        previous.Privileges[0].Luid.LowPart  = luidLow_;
        previous.Privileges[0].Luid.HighPart = luidHigh_;
        previous.Privileges[0].Attributes    = previousAttributes_;
        ::AdjustTokenPrivileges(token_, FALSE, &previous, 0, nullptr, nullptr);
    }
    ::CloseHandle(token_);
}
#endif


void zen::shutdownSystem() //throw FileError
{
    assert(runningOnMainThread());
    if (runningOnMainThread())
        onSystemShutdownRunTasks();
#if defined ZEN_WIN
    try
    {
        //interactive users have the privilege, but it is disabled in a process until asked for
        const impl::PrivilegeGuard shutdownPrivilege(L"SeShutdownPrivilege" /*SE_SHUTDOWN_NAME*/); //throw SysError

        //EWX_POWEROFF: shut down and turn off the power; EWX_FORCEIFHUNG: only programs that don't respond are ended by force, others
        //may still ask to save (EWX_FORCE would lose their data)
        if (!::ExitWindowsEx(EWX_POWEROFF | EWX_FORCEIFHUNG,
                             SHTDN_REASON_MAJOR_APPLICATION | SHTDN_REASON_MINOR_OTHER | SHTDN_REASON_FLAG_PLANNED))
            THROW_LAST_SYS_ERROR("ExitWindowsEx");
        //returns at once: the shutdown goes on in the background
    }
    catch (const SysError& e) { throw FileError(_("Unable to shut down the system."), e.toString()); }
#else
    try
    {
#if defined ZEN_MAC //Apple event to System Events: no admin rights, but the user may be asked once to allow automation of "System Events"
        auto [exitCode, output] = consoleExecute(R"(osascript -e 'tell application "System Events" to shut down')", std::nullopt /*timeoutMs*/); //throw SysError, (SysErrorTimeOut)
#else
        //https://linux.die.net/man/2/reboot => needs admin rights!
        //"systemctl" should work without admin rights:
        auto [exitCode, output] = consoleExecute("systemctl poweroff", std::nullopt /*timeoutMs*/); //throw SysError, (SysErrorTimeOut)
#endif
        trim(output);
        if (!output.empty()) //see comment in suspendSystem()
            throw SysError(utfTo<std::wstring>(output));

    }
    catch (const SysError& e) { throw FileError(_("Unable to shut down the system."), e.toString()); }
#endif
}


void zen::suspendSystem() //throw FileError
{
#if defined ZEN_WIN
    try
    {
        const impl::PrivilegeGuard shutdownPrivilege(L"SeShutdownPrivilege" /*SE_SHUTDOWN_NAME*/); //throw SysError

        if (!::SetSuspendState(FALSE,  //BOOLEAN bHibernate
                               FALSE,  //BOOLEAN bForce: "no effect"
                               FALSE)) //BOOLEAN bWakeupEventsDisabled: scheduled tasks may still wake the system
            THROW_LAST_SYS_ERROR("SetSuspendState");
        //returns after the system woke up again
    }
    catch (const SysError& e) { throw FileError(_("Unable to shut down the system."), e.toString()); }
#else
    try
    {
#if defined ZEN_MAC //no admin rights needed
        auto [exitCode, output] = consoleExecute("pmset sleepnow", std::nullopt /*timeoutMs*/); //throw SysError, (SysErrorTimeOut)
        if (exitCode != 0)
            throw SysError(formatSystemError("pmset sleepnow", replaceCpy(_("Exit code %x"), L"%x", numberTo<std::wstring>(exitCode)),
                                             utfTo<std::wstring>(trimCpy(output))));
        return; //prints "Sleeping now..." on success
#else
        //"systemctl" should work without admin rights:
        auto [exitCode, output] = consoleExecute("systemctl suspend", std::nullopt /*timeoutMs*/); //throw SysError, (SysErrorTimeOut)
#endif
        trim(output);
        //why does "systemctl suspend" return exit code 1 despite apparent success!??
        if (!output.empty()) //at least we can assume "no output" on success
            throw SysError(utfTo<std::wstring>(output));

    }
    catch (const SysError& e) { throw FileError(_("Unable to shut down the system."), e.toString()); }
#endif
}


void zen::terminateProcess(int exitCode)
{
    std::quick_exit(exitCode); //[[noreturn]]; "Causes normal program termination to occur without completely cleaning the resources." => perfect


    for (;;) //why still here?? => crash deliberately!
        *reinterpret_cast<volatile int*>(0) = 0; //crude but at least we'll get crash dumps *if* it ever happens
}


//Command line alternatives:
    //macOS: Shut down: osascript -e 'tell application "System Events" to shut down'   (sudo shutdown -h now needs admin)
    //       Sleep:     pmset sleepnow
    //       Log off:   osascript -e 'tell application "System Events" to log out'
    //Shut down:  systemctl poweroff      //alternative requiring admin: sudo shutdown -h 1
    //Sleep:      systemctl suspend       //alternative requiring admin: sudo pm-suspend
    //Log off:    gnome-session-quit --no-prompt
    //      alternative requiring admin: sudo killall Xorg
    //      alternative without admin: dbus-send --session --print-reply --dest=org.gnome.SessionManager /org/gnome/SessionManager org.gnome.SessionManager.Logout uint32:1



namespace
{
using ShutdownTaskList = std::vector<std::weak_ptr<const std::function<void()>>>;
constinit Global<ShutdownTaskList> globalShutdownTasks;
GLOBAL_RUN_ONCE(globalShutdownTasks.set(std::make_unique<ShutdownTaskList>()));
}


void zen::onSystemShutdownRegister(const SharedRef<std::function<void()>>& task)
{
    assert(runningOnMainThread());

    const auto& tasks = globalShutdownTasks.get();
    assert(tasks);
    if (tasks)
        tasks->push_back(task.ptr());
}


void zen::onSystemShutdownRunTasks()
{
    assert(runningOnMainThread()); //no multithreading! else: after taskWeak.lock() task() references may go out of scope! (e.g. "this")

    const auto& tasks = globalShutdownTasks.get();
    assert(tasks);
    if (tasks)
        for (const std::weak_ptr<const std::function<void()>>& taskWeak : *tasks)
            if (const std::shared_ptr<const std::function<void()>>& task = taskWeak.lock())
                try
                { (*task)(); }
                catch (...) { assert(false); }

    globalShutdownTasks.set(nullptr); //trigger assert in onSystemShutdownRegister(), just in case...
}
