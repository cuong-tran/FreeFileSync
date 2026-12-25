// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "application.h"
#include "main_dlg.h"
#include <zen/file_access.h>
#include <zen/shutdown.h>
#include <zen/resolve_path.h>
#include <wx/clipbrd.h>
#include <wx/event.h>
#include <wx/tooltip.h>
#include <wx+/darkmode.h>
#include <wx+/image_resources.h>
#include "config.h"
#include "../crash_report_init.h"
#include "../localization.h"
#include "../ffs_paths.h"
#include "../return_codes.h"
#include <zen/build_info.h>
#if defined ZEN_MAC
    #include <wx/dialog.h> //wxDialog::OSXHasModalDialogsOpen()
    #include <wx/utils.h>  //wxBell()
    #include <wx+/popup_dlg.h>
#endif

#if defined ZEN_LINUX
    #include <gtk/gtk.h>
#elif defined ZEN_MAC
    #include <signal.h> //signal(): on Linux it comes with <gtk/gtk.h>
#elif defined ZEN_WIN
    #include <signal.h>
    #include <zen/file_io.h>
    #include <zen/time.h>
    #include <zen/win.h>
    #include "../startup_error_win.h"
#endif

using namespace zen;
using namespace rts;

using fff::FfsExitCode;


#ifdef __WXGTK3__ //see FFS's application.cpp
GLOBAL_RUN_ONCE(
    const char* displEnv = ::getenv("DISPLAY"); //no extended error reporting
    if (!displEnv || ::strlen(displEnv) == 0)
    if (::setenv("DISPLAY", ":0", true /*overwrite*/) != 0)
        logExtraError(_("Error during process initialization.") + L"\n\n" + formatSystemError("setenv(DISPLAY, :0)", getLastError()));

        ::gdk_set_allowed_backends("x11,*"); //call *before* gtk_init()

        //workaround for lost mouse scrolling events when moving at the same time: https://bugs.kde.org/show_bug.cgi?id=348270
        if (::setenv("GDK_CORE_DEVICE_EVENTS", "1", true /*overwrite*/) != 0)
            logExtraError(_("Error during process initialization.") + L"\n\n" + formatSystemError("setenv(GDK_CORE_DEVICE_EVENTS, 1)", getLastError()));
        );
#endif


IMPLEMENT_APP(Application)


namespace
{
#if defined ZEN_WIN
bool startFailed = false;
#endif

bool notifyAppError(const std::wstring& msg) //false: nobody could be told (Windows only)
{
    //error handling strategy unknown and no sync log output available at this point!
#if defined ZEN_WIN //a GUI program has no stderr of its own
    return fff::showStartupError(msg, L"RealTimeSync");
#else
    std::cerr << utfTo<std::string>(_("Error") + L": " + msg) + '\n';
    return true;
#endif
    //alternative0: std::wcerr: cannot display non-ASCII at all, so why does it exist???
    //alternative1: wxSafeShowMessage => NO console output on Debian x86, WTF!
    //alternative2: wxMessageBox() => works, but we probably shouldn't block during command line usage
}
}


bool Application::OnInit()
{
    //do not call wxApp::OnInit() to avoid using wxWidgets command line parser

#if defined ZEN_WIN
    ::SetErrorMode(SEM_FAILCRITICALERRORS); //see FreeFileSync's application.cpp

    //nobody there to be told: a log file in the configuration folder, as FreeFileSync does
    initExtraLog([logFilePath = appendPath(fff::getConfigDirPath(), Zstr("ErrorLog ") + formatTime(Zstr("%Y-%m-%d %H%M%S")) + Zstr('.') +
                                           printNumber<Zstring>(Zstr("%03d"), static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>( //[ms]: two scheduled jobs at a time
                                                                    std::chrono::system_clock::now().time_since_epoch()).count() % 1000)) +
                                           Zstr(" RealTimeSync.txt"))](const ErrorLog& log)
#else
    initExtraLog([](const ErrorLog& log) //don't call functions depending on global state (which might be destroyed already!)
#endif
    {
        std::wstring msg;
        for (const LogEntry& e : log)
            msg += utfTo<std::wstring>(formatMessage(e));
        trim(msg);
#if defined ZEN_WIN
        if (!notifyAppError(msg))
            try { setFileContent(logFilePath, utfTo<std::string>(msg) + "\r\n", nullptr /*notifyUnbufferedIO*/); } //throw FileError
            catch (const FileError&) { assert(false); }
#else
        notifyAppError(msg);
#endif
    });

    fff::startCrashReporting("RealTimeSync"); //as early as possible, but after initExtraLog(): getConfigDirPath() may log

    //tentatively set program language to OS default until GlobalSettings.xml is read later
    try { fff::localizationInit(appendPath(fff::getResourceDirPath(), Zstr("Languages.zip"))); } //throw FileError
    catch (const FileError& e) { logExtraError(e.toString()); }

    GlobalConfig globalCfg;
    try { globalCfg = getGlobalConfig(); } //throw FileError
    catch (const FileError& e) { logExtraError(e.toString()); }

    fff::applyCrashReportSetting("RealTimeSync", globalCfg.crashReports);
    //RealTimeSync runs for days: follow an answer FreeFileSync stores meanwhile (crash_report_init.h)
    fff::startCrashReportSettingWatch(appendPath(fff::getConfigDirPath(), Zstr("GlobalSettings.xml")), globalCfg.crashReports);

    try { fff::setLanguage(globalCfg.programLanguage); } //throw FileError
    catch (const FileError& e) { logExtraError(e.toString()); }

    try { imageResourcesInit(appendPath(fff::getResourceDirPath(), Zstr("Icons.zip"))); }
    catch (const FileError& e) { logExtraError(e.toString()); } //not critical in this context

#if defined ZEN_LINUX
    auto loadCSS = [&](const char* fileName)
    {
        GtkCssProvider* provider = ::gtk_css_provider_new();
        ZEN_ON_SCOPE_EXIT(::g_object_unref(provider));

        GError* error = nullptr;
        ZEN_ON_SCOPE_EXIT(if (error) ::g_error_free(error));

        ::gtk_css_provider_load_from_path(provider, //GtkCssProvider* css_provider
                                          appendPath(fff::getResourceDirPath(), fileName).c_str(), //const gchar* path
                                          &error); //GError** error
        if (error)
            throw SysError(formatGlibError("gtk_css_provider_load_from_path", error));

        ::gtk_style_context_add_provider_for_screen(::gdk_screen_get_default(),               //GdkScreen* screen
                                                    GTK_STYLE_PROVIDER(provider),             //GtkStyleProvider* provider
                                                    GTK_STYLE_PROVIDER_PRIORITY_APPLICATION); //guint priority
    };
    try
    {
        loadCSS("Gtk3Styles.css"); //throw SysError
    }
    catch (const SysError& e)
    {
        std::cerr << "[RealTimeSync] " + utfTo<std::string>(e.toString()) + "\n" "Loading GTK3\'s old CSS format instead..." "\n";
        try
        {
            loadCSS("Gtk3Styles.old.css"); //throw SysError
        }
        catch (const SysError& e3) { logExtraError(_("Failed to update the color theme.") + L"\n\n" + e3.toString()); }
    }
#elif defined ZEN_MAC
    //no GTK CSS (Gtk3Styles.css): wxOSX uses native Cocoa controls
#endif

#if defined ZEN_LINUX
    /* we're a GUI app: ignore SIGHUP when the parent terminal quits! (or process is killed!)
            => the FFS launcher will still be killed => fine
            => macOS: apparently not needed! interestingly the FFS launcher does receive SIGHUP and *is* killed  */
    if (sighandler_t oldHandler = ::signal(SIGHUP, SIG_IGN);
        oldHandler == SIG_ERR)
        logExtraError(_("Error during process initialization.") + L"\n\n" + formatSystemError("signal(SIGHUP)", getLastError()));
    else assert(!oldHandler);
#elif defined ZEN_MAC
    //SIGHUP: not needed on macOS (see comment above); sighandler_t is glibc-only anyway
#endif


#if !defined ZEN_WIN //no signals for this
    /* prevent process termination on broken sockets/pipes and have send()/write() return EPIPE instead.
       => global alternative to ::send(..., MSG_NOSIGNAL) on Linux and ::setsockopt(SO_NOSIGPIPE) on macOS */
    if (auto oldHandler = ::signal(SIGPIPE, SIG_IGN);
        oldHandler == SIG_ERR)
        logExtraError(_("Error during process initialization.") + L"\n\n" + formatSystemError("signal(SIGPIPE)", getLastError()));
    else assert(!oldHandler);
#endif

    try { colorThemeInit(*this, globalCfg.appColorTheme); } //throw FileError
    catch (const FileError& e) { logExtraError(e.toString()); } //not critical in this context

    //Windows User Experience Interaction Guidelines: tool tips should have 5s timeout, info tips no timeout => compromise:
    wxToolTip::Enable(true); //wxWidgets screw-up: wxToolTip::SetAutoPop is no-op if global tooltip window is not yet constructed: wxToolTip::Enable creates it
    wxToolTip::SetAutoPop(15'000); //https://docs.microsoft.com/en-us/windows/win32/uxguide/ctrl-tooltips-and-infotips

    SetAppName(L"RealTimeSync"); //if not set, defaults to executable name


    auto onSystemShutdown = [](int /*unused*/ = 0)
    {
        onSystemShutdownRunTasks(); //Linux/macOs: allocating memory during SIGTERM callback entails small deadlock risk

        //it's futile to try and clean up while the process is in full swing (CRASH!) => just terminate!
        terminateProcess(static_cast<int>(FfsExitCode::cancelled));
    };
    Bind(wxEVT_QUERY_END_SESSION, [onSystemShutdown](wxCloseEvent& event) { onSystemShutdown(); }); //can veto
    Bind(wxEVT_END_SESSION,       [onSystemShutdown](wxCloseEvent& event) { onSystemShutdown(); }); //can *not* veto
    if (auto /*sighandler_t n.a. on macOS*/ oldHandler = ::signal(SIGTERM, onSystemShutdown);//"graceful" exit requested, unlike SIGKILL
        oldHandler == SIG_ERR)
        logExtraError(_("Error during process initialization.") + L"\n\n" + formatSystemError("signal(SIGTERM)", getLastError()));
    else assert(!oldHandler);

    //Note: app start is deferred:  -> see FreeFileSync
    CallAfter([&] { onEnterEventLoop(); });

    return true; //true: continue processing; false: exit immediately
}


#if defined ZEN_MAC
void Application::MacOpenFiles(const wxArrayString& fileNames)
{
    std::vector<Zstring> filePaths;
    for (const wxString& fileName : fileNames)
        filePaths.push_back(utfTo<Zstring>(fileName));

    if (!eventLoopEntered_) //launched by Finder: wxOSX calls MacOpenFiles() after OnInit(), before onEnterEventLoop() runs
        macOpenFilesAtLaunch_.insert(macOpenFilesAtLaunch_.end(), filePaths.begin(), filePaths.end()); //=> checked and handled like command line arguments
    else if (auto mainDlg = dynamic_cast<MainDialog*>(GetTopWindow());
             mainDlg && !filePaths.empty())
    {
        //hidden while monitoring, or a modal dialog is open => don't replace the configuration underneath
        if (!mainDlg->IsShown() || !mainDlg->IsEnabled() || wxDialog::OSXHasModalDialogsOpen())
        {
            wxBell();
            return;
        }

        try
        {
            const Zstring& filePath = getResolvedFilePath(filePaths[0]); //the same checks as for command line arguments
            if (!endsWithAsciiNoCase(filePath, Zstr(".ffs_real")) &&
                !endsWithAsciiNoCase(filePath, Zstr(".ffs_batch")))
                throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(filePath)),
                                _("Unexpected file extension:") + L' ' + fmtPath(getFileExtension(filePath)) + L'\n' +
                                _("Expected:") + L" ffs_real, ffs_batch");

            mainDlg->loadConfig(filePath); //like dropping the files on the main window
            mainDlg->Raise();
        }
        catch (const FileError& e) { showNotificationDialog(mainDlg, DialogInfoType::error, PopupDialogCfg().setDetailInstructions(e.toString())); }
    }
}
#endif


void Application::onEnterEventLoop()
{
#if defined ZEN_MAC
    eventLoopEntered_ = true;
#endif
    //wxWidgets app exit handling is weird... we want to exit only if the logical main window is closed, not just *any* window!
    wxTheApp->SetExitOnFrameDelete(false); //prevent popup-windows from becoming temporary top windows leading to program exit after closure
    ZEN_ON_SCOPE_EXIT(if (!wxTheApp->GetExitOnFrameDelete()) wxTheApp->ExitMainLoop()); //quit application, if no main window was set (batch silent mode)

    //try to set config/batch- filepath set by %1 parameter
    std::vector<Zstring> commandArgs;

    try
    {
#if defined ZEN_LINUX || defined ZEN_WIN
        for (int i = 1; i < argc; ++i)
        {
            const Zstring& filePath = getResolvedFilePath(utfTo<Zstring>(argv[i]));
#elif defined ZEN_MAC //plus the files Finder asked to open at launch (see MacOpenFiles()): checked the same way
        std::vector<Zstring> launchArgs;
        for (int i = 1; i < argc; ++i)
            launchArgs.push_back(utfTo<Zstring>(argv[i]));
        launchArgs.insert(launchArgs.end(), macOpenFilesAtLaunch_.begin(), macOpenFilesAtLaunch_.end());
        macOpenFilesAtLaunch_.clear();

        for (const Zstring& launchArg : launchArgs)
        {
            const Zstring& filePath = getResolvedFilePath(launchArg);
#else
    #error "not implemented for this platform"
#endif
#if 0
            if (!fileAvailable(filePath)) //...be a little tolerant
                for (const Zchar* ext : {Zstr(".ffs_real"), Zstr(".ffs_batch")})
                    if (fileAvailable(filePath + ext))
                        filePath += ext;
#endif
            if (endsWithAsciiNoCase(filePath, Zstr(".ffs_real")) ||
                endsWithAsciiNoCase(filePath, Zstr(".ffs_batch")))
                commandArgs.push_back(filePath);
            else
                throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", fmtPath(filePath)),
                                _("Unexpected file extension:") + L' ' + fmtPath(getFileExtension(filePath)) + L'\n' +
                                _("Expected:") + L" ffs_real, ffs_batch");
        }

        Zstring cfgFilePath;
        if (!commandArgs.empty())
            cfgFilePath = commandArgs[0];

#if defined ZEN_WIN
        //the main window would show the error in a dialog and wait for somebody to correct the settings: forever in an invisible session
        if (!fff::haveVisibleDesktop())
        {
            if (cfgFilePath.empty())
                throw FileError(replaceCpy(_("Cannot open file %x."), L"%x", L"\"\""), _("Expected:") + L" ffs_real, ffs_batch");

            const auto& [cfg, warningMsg] = readRealOrBatchConfig(cfgFilePath); //throw FileError
            if (!warningMsg.empty())
                throw FileError(warningMsg);

            //the same checks as in runFolderMonitor()
            if (std::all_of(cfg.directories.begin(), cfg.directories.end(), [](const Zstring& str) { return trimCpy(str).empty(); }))
                throw FileError(_("A folder input field is empty."), fmtPath(cfgFilePath));
            if (trimCpy(cfg.commandline).empty())
                throw FileError(replaceCpy(_("Command %x failed."), L"%x", fmtPath(Zstring())), fmtPath(cfgFilePath));
        }
#endif
        MainDialog::create(cfgFilePath);
    }
    catch (const FileError& e)
    {
#if defined ZEN_WIN
        startFailed = true;
        if (!notifyAppError(e.toString()))
            logExtraError(e.toString()); //=> log file, see initExtraLog()
#else
        notifyAppError(e.toString());
#endif
    }
}


int Application::OnExit()
{
    [[maybe_unused]] const bool rv = wxClipboard::Get()->Flush(); //see wx+/context_menu.h
    //assert(rv); -> fails if clipboard wasn't used
    fff::localizationCleanup();
    imageResourcesCleanup();
    fff::stopCrashReportSettingWatch();
    shutdownCrashReporting();
    return wxApp::OnExit();
}


wxLayoutDirection Application::GetLayoutDirection() const { return languageLayoutIsRtl() ? wxLayout_RightToLeft : wxLayout_LeftToRight; }


int Application::OnRun()
{
#if wxUSE_EXCEPTIONS
#error why is wxWidgets uncaught exception handling enabled!?
#endif

    //exception => Windows: let it crash and create mini dump!!! Linux/macOS: std::exception::what() logged to console
        [[maybe_unused]] const int rc = wxApp::OnRun();
#if defined ZEN_WIN //for Task Scheduler
    if (startFailed)
        return static_cast<int>(FfsExitCode::exception);
#endif
    return static_cast<int>(FfsExitCode::success); //process exit code
}
