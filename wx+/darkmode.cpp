// *****************************************************************************
// * This file is part of the FreeFileSync project. It is distributed under    *
// * GNU General Public License: https://www.gnu.org/licenses/gpl-3.0          *
// * Copyright (C) Zenju (zenju AT freefilesync DOT org) - All Rights Reserved *
// *****************************************************************************

#include "darkmode.h"
#include <memory>
#include <zen/sys_version.h>
#include <zen/build_info.h>
#include <wx/settings.h>
#include <wx/window.h>
#include "color_tools.h"
#if defined ZEN_LINUX
    #include <gtk/gtk.h>
#elif defined ZEN_MAC
    #include "darkmode_mac.h"
#endif

using namespace zen;


#ifdef ZEN_WX_NO_COLOR_HOOK //set by the Makefile if wx/settings.h lacks the wxColorHook patch from Bugs.txt
//declare the hook ourselves so that unpatched wxWidgets builds still compile: wxSystemSettings::GetColour() will not consult it,
//so the enhanced contrast for wxSYS_COLOUR_GRAYTEXT is lost, but the color theme otherwise works as usual
struct wxColorHook
{
    virtual ~wxColorHook() {}
    virtual wxColor getColor(wxSystemColour index) const = 0;
};

inline std::unique_ptr<wxColorHook>& refGlobalColorHook()
{
    static std::unique_ptr<wxColorHook> globalColorHook;
    return globalColorHook;
}
#endif


bool zen::darkModeAvailable()
{
#if defined ZEN_WIN //wxMSW: since Windows 10 1903, e.g. not on Windows Server 2019
    static const bool available = []
    {
        try
        {
            const std::wstring osVersion = zen::impl::getOsVersionRaw().osVersionRaw; //throw SysError; "10.0.17763"
            const int buildNumber = stringTo<int>(afterLast(osVersion, L'.', IfNotFoundReturn::none));
            return buildNumber >= 18362;
        }
        catch (const SysError&) { return false; }
    }();
    return available;
#else
    return true;
#endif
}


namespace
{
class SysColorsHook : public wxColorHook
{
public:

    wxColor getColor(wxSystemColour index) const override
    {
        //fix contrast e.g. Ubuntu's Adwaita-Dark theme and macOS dark mode:
        if (index == wxSYS_COLOUR_GRAYTEXT)
            return colGreyTextEnhContrast_;
#if 0
        auto colToString = [](wxColor c) { return utfTo<std::string>(c.GetAsString(wxC2S_HTML_SYNTAX)); /* #RRGGBB(AA) */ };
        std::cerr << "wxSYS_COLOUR_GRAYTEXT " << colToString(wxSystemSettingsNative::GetColour(wxSYS_COLOUR_GRAYTEXT)) << "\n";
#endif
        return wxSystemSettingsNative::GetColour(index); //fallback
    }

private:
    const wxColor colGreyTextEnhContrast_ =
        enhanceContrast(wxSystemSettingsNative::GetColour(wxSYS_COLOUR_GRAYTEXT),
                        wxSystemSettingsNative::GetColour(wxSYS_COLOUR_WINDOW), 4.5 /*contrastRatioMin*/); //W3C recommends >= 4.5
};


std::optional<bool> globalDefaultThemeIsDark;
wxColor globalGrayTextColor; //the wxSYS_COLOUR_GRAYTEXT the windows were made with: see updateDerivedSystemColors()
}


void zen::colorThemeInit(wxApp& app, ColorTheme colTheme) //throw FileError
{
    assert(!refGlobalColorHook());
    assert(wxTopLevelWindows.empty());

    globalDefaultThemeIsDark = wxSystemSettings::GetAppearance().AreAppsDark();
    ZEN_ON_SCOPE_EXIT(if (!refGlobalColorHook()) refGlobalColorHook() = std::make_unique<SysColorsHook>(); //*after* SetAppearance()
                      globalGrayTextColor = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));

    //caveat: on macOS there are more themes than light/dark: https://developer.apple.com/documentation/appkit/nsappearance/name-swift.struct
#if defined ZEN_WIN
    /*  wxMSW: light, unless asked for something else, and only before the first window is created
        "System": the system's theme at the start, until the next start. With ColorTheme::System, wxWidgets would follow each switch of the system
        with the colors, but not with the windows that exist already: a mix of light and dark
        no dark mode on this Windows version, e.g. settings from another computer: light, and no error, which would become part of each log   */
    if (!darkModeAvailable())
        return;
    const bool wantDark = colTheme == ColorTheme::Dark || (colTheme == ColorTheme::System && *globalDefaultThemeIsDark);

    if (const wxApp::AppearanceResult rv = app.SetAppearance(wantDark ? ColorTheme::Dark : ColorTheme::Light);
        rv == wxApp::AppearanceResult::Failure && colTheme == ColorTheme::Dark) //else: no dark mode support, e.g. Wine => light is fine
        throw FileError(_("Failed to update the color theme."), formatSystemError("wxApp::SetAppearance", L"", L"" /*errorMsg*/));
#else
    if (colTheme != ColorTheme::System && //"System" is already the default for macOS/Linux(GTK3)
        darkModeAvailable())
        changeColorTheme(colTheme); //throw (ErrorRestartRequired), FileError
#endif
}


void zen::colorThemeCleanup()
{
    assert(refGlobalColorHook());
    refGlobalColorHook().reset();
}


void zen::updateDerivedSystemColors(ColorTheme currentTheme)
{
    /*  "System" in equalAppearance() means the system's appearance: follow it while the app itself follows the system. With an
        explicit Light/Dark theme the app's appearance no longer tells what the system has, and wxOSX reports no switch then; on
        macOS that value is not needed then: changeColorTheme(System) hands the appearance back to the system  */
    if (currentTheme == ColorTheme::System)
        globalDefaultThemeIsDark = wxSystemSettings::GetAppearance().AreAppsDark();

    if (refGlobalColorHook()) //SysColorsHook keeps the enhanced gray text color of the appearance it was created for
        refGlobalColorHook() = std::make_unique<SysColorsHook>();

    /*  the generated dialog code sets SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT)) once: a fixed color,
        which a new appearance doesn't change => windows still showing the old gray get the new one (all top-level windows)  */
    if (const wxColor grayNew = wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT);
        grayNew != globalGrayTextColor)
    {
        const wxColor grayOld = globalGrayTextColor;
        globalGrayTextColor = grayNew;

        auto updateGray = [&](wxWindow& win, auto& updateGrayRef) -> void
        {
            if (win.GetForegroundColour() == grayOld)
            {
                win.SetForegroundColour(grayNew);
                win.Refresh();
            }
            for (wxWindow* child : win.GetChildren())
                updateGrayRef(*child, updateGrayRef);
        };
        for (wxWindow* tlw : wxTopLevelWindows)
            updateGray(*tlw, updateGray);
    }
}


bool zen::equalAppearance(ColorTheme colTheme1, ColorTheme colTheme2)
{
    if (colTheme1 == ColorTheme::System) colTheme1 = *globalDefaultThemeIsDark ? ColorTheme::Dark : ColorTheme::Light;
    if (colTheme2 == ColorTheme::System) colTheme2 = *globalDefaultThemeIsDark ? ColorTheme::Dark : ColorTheme::Light;
    return colTheme1 == colTheme2;
}


void zen::changeColorTheme(ColorTheme colTheme) //throw ErrorRestartRequired, FileError
{
#if defined ZEN_MAC //"System": really follow the system again, also through later switches (wxEVT_SYS_COLOUR_CHANGED redraws the rest)
    if (colTheme == ColorTheme::System)
    {
        macos::followSystemAppearance();
        globalDefaultThemeIsDark = wxSystemSettings::GetAppearance().AreAppsDark();
        refGlobalColorHook() = std::make_unique<SysColorsHook>();
        return;
    }
#endif
#if defined ZEN_WIN //the windows keep the theme they were created with: see colorThemeInit()
    throw ErrorRestartRequired(_("Failed to update the color theme."));
#endif
    if (colTheme == ColorTheme::System) //SetAppearance(System) isn't working reliably! surprise!?
        colTheme = *globalDefaultThemeIsDark ? ColorTheme::Dark : ColorTheme::Light;

    try
    {
        if (const wxApp::AppearanceResult rv = wxTheApp->SetAppearance(colTheme);
            rv != wxApp::AppearanceResult::Ok)
            assert(rv != wxApp::AppearanceResult::CannotChange), //unused since wx 3.3.4
                   throw SysError(formatSystemError("wxApp::SetAppearance", L"", L"" /*errorMsg*/));
                
        refGlobalColorHook() = std::make_unique<SysColorsHook>();
    }
    catch (const SysError& e) { throw FileError(_("Failed to update the color theme."), e.toString()); }
}
