// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************
#pragma once

#include <string>
#include <vector>
#include "build_info.h"
#include "sys_error.h"


/*  Crash reporting, chosen at build time (see the makefiles):
    - crash_report_sentry.cpp: sentry-native with its Crashpad backend ("make FFS_SENTRY=1 SENTRY_DSN=...")
    - crash_report_none.cpp:   empty implementation, the default: no reporting code at all

    Only crashes (minidumps) and reportInternalError() are sent; never sync logs or FileError texts shown to users.
    Uploads need consent: nothing leaves the machine before setCrashReportingConsent(CrashReportConsent::given). Reports made
    while the consent is unknown are kept and sent once it is given, or dropped once it is revoked.
    Texts (messages, breadcrumbs, exception values) are scrubbed of paths, user and host name (zen/crash_scrub.h); a minidump
    can't be scrubbed on the client: it contains the paths of the loaded modules and the memory of the threads' stacks, which can hold
    names of files and folders the program was working with, and with them the user name. The saved CPU registers can hold a few
    bytes of text the program handled last. The environment and the command line are not copied into it (patches for Crashpad, see
    .github/build/build-sentry-native.sh); single values can still be on a stack.                                               */
namespace zen
{
//values compiled in by the build (FFS_SENTRY=1), all empty in the empty implementation
struct CrashReportBuildInfo
{
    std::string dsn;
    std::string environment; //"ci", "release" or "dev"
    std::string gitSha;      //short commit hash, or empty if unknown
    std::string handlerFileName; //the crash handler executable that ships next to the app, e.g. "crashpad_handler"
};
const CrashReportBuildInfo& getCrashReportBuildInfo();


struct CrashReportConfig
{
    bool enabled = false;    //false: initCrashReporting() is a no-op
    std::string dsn;
    std::string release;     //e.g. "freefilesync@14.13+1a2b3c4"
    std::string environment;
    std::string appName;     //"FreeFileSync" or "RealTimeSync": sent as tag "app"
    Zstring databasePath;    //folder for pending reports and run state (created if missing)
    Zstring handlerPath;     //crash handler executable (crashpad_handler); reporting stays off if it is missing
    Zstring caCertPath;      //optional: CA bundle for the HTTPS upload (empty: the system's)
    std::vector<std::string> privateWords; //removed from report texts in addition to paths, e.g. user and host name (zen/crash_scrub.h)
};

//true if built with a crash reporting implementation; false in the empty build
bool isCrashReportingAvailable();

//call once, as early as possible; until setCrashReportingConsent() the consent stored by the last process applies
void initCrashReporting(const CrashReportConfig& cfg); //throw SysError

//true after a successful initCrashReporting() and before shutdownCrashReporting()
bool isCrashReportingActive();

enum class CrashReportConsent
{
    unknown, //no answer in this process: nothing of its own is sent; the stored state shared with other processes stays
             //as it is: kept reports wait for an answer if there is none yet
    given,   //send, including the reports kept so far
    revoked, //send nothing; reports kept so far are deleted
};
//set it after every init from the user's setting: all processes share one report database, and its stored consent
//is whatever the last process set
void setCrashReportingConsent(CrashReportConsent consent);

//flushes pending events (bounded wait); safe to call when not initialized. Also runs on std::quick_exit() (zen::terminateProcess())
void shutdownCrashReporting();

//context attached to the next crash or internal error report; must not contain sync data
void addCrashBreadcrumb(const std::string& category, const std::wstring& message);

//report an unexpected internal error (a bug, not a user-facing error such as FileError)
void reportInternalError(const std::wstring& message);


//deliberate failures for testing the reporting pipeline in CI (no-op in the empty build)
enum class TestCrash
{
    segv,
    segvOtherThread, //not on the main thread
    abort,
    internalError,
#if defined ZEN_WIN
    heapCorruption, //detected by Windows itself
    fastFail, //the one kind that is not reported (see "Crash reporting" in CONTRIBUTING.md)
#endif
};
void triggerTestCrash(TestCrash kind);
}
