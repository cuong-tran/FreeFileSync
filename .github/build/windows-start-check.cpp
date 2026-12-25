// Start check for the Windows apps (CI), the counterpart of check-app-starts.sh and check-mac-app-starts.sh. A program of its own, so that the
// same check runs on Windows and under Wine, which has no PowerShell. Built by "windows-report.sh start-check-exe", used by
// check-windows-apps.sh. Starts the app, waits for a visible window whose title matches, gives an error popup 3 s to appear, saves screenshots,
// closes the window like a user does (WM_CLOSE) and waits for the app to end. Fails if
//   - the app ends before it shows that window, or by itself afterwards, or not at all after its window was closed,
//   - another window of the app is titled like an error or warning, or is a message box,
//   - it ends with another exit code than 0 (or --exit-code).
//
// usage: windows-start-check.exe [--timeout <seconds>] [--screenshot <file prefix>] [--command <menu item> [--minimize]] [--switch-theme]
//                                [--no-window [--message-box] [--exit-code <n>] [--invisible-session]] <title regex> <app.exe> [<argument>...]
//   --screenshot: <prefix>-screen.png (the whole screen) and <prefix>-window<n>.png (each window of the app)
//   --command:    a menu item (regex for its text): choose it, and expect a dialog, which is closed again before the main window
//   --minimize:   minimize and restore that dialog: the main window has to follow
//   --switch-theme: switch Windows from light to dark apps while the app runs (registry value AppsUseLightTheme, restored afterwards: throwaway
//                 machines only): the main window must look the same; <prefix>-switched-window1.png
//   --no-window:  a batch run: no window is expected; wait until the app ends (the title regex is ignored); a message box still fails
//   --message-box: the app has to show one, e.g. about an error at the start; it is closed, and the app has to end then
//   --exit-code:  the app has to end with this code
//   --invisible-session: start the app in a window station that nobody can see, as Task Scheduler does ("run whether user is logged on or not")

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <regex>
#include <string>
#include <vector>
#include <windows.h>
#include <tlhelp32.h>
#include <zlib.h>


namespace
{
std::string toUtf8(const std::wstring& str)
{
    std::string out(str.size() * 4 + 1, '\0');
    out.resize(static_cast<size_t>(::WideCharToMultiByte(CP_UTF8, 0, str.c_str(), static_cast<int>(str.size()), out.data(), static_cast<int>(out.size()), nullptr, nullptr)));
    return out;
}


std::wstring quoteArg(const std::wstring& arg) //for the C runtime's parser
{
    std::wstring out = L"\"";
    size_t backslashes = 0;
    for (const wchar_t c : arg)
    {
        if (c == L'\\')
            ++backslashes;
        else
        {
            if (c == L'"')
                out += std::wstring(backslashes + 1, L'\\');
            backslashes = 0;
        }
        out += c;
    }
    return out + std::wstring(backslashes, L'\\') + L'"';
}


struct Window
{
    HWND hwnd;
    std::wstring title;
    std::wstring className;
    RECT rect;
};

std::vector<Window> getWindows(DWORD processId) //visible top-level windows, front to back
{
    struct Context { DWORD processId; std::vector<Window> windows; } ctx{processId, {}};
    ::EnumWindows([](HWND hwnd, LPARAM lParam) -> BOOL
    {
        auto& c = *reinterpret_cast<Context*>(lParam);
        DWORD pid = 0;
        ::GetWindowThreadProcessId(hwnd, &pid);
        if (pid == c.processId && ::IsWindowVisible(hwnd))
        {
            wchar_t title[500] = {}, className[200] = {};
            ::GetWindowTextW(hwnd, title, 500);
            ::GetClassNameW(hwnd, className, 200);
            Window win{hwnd, title, className, {}};
            ::GetWindowRect(hwnd, &win.rect);
            if (win.rect.right > win.rect.left && win.rect.bottom > win.rect.top && win.className != L"tooltips_class32")
                c.windows.push_back(win);
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&ctx));
    return ctx.windows;
}


bool hasErrorTitle(const Window& win)
{
    static const std::wregex errorTitle(L"error|warning|exception|assert", std::regex::icase);
    return std::regex_search(win.title, errorTitle);
}

bool looksLikeError(const Window& win) { return win.className == L"#32770" /*message box, dialog*/ || hasErrorTitle(win); } //if no dialog is expected


UINT findMenuCommand(HMENU menu, const std::wregex& text) //0 if not found
{
    for (int i = 0; i < ::GetMenuItemCount(menu); ++i)
        if (const HMENU subMenu = ::GetSubMenu(menu, i))
        {
            if (const UINT id = findMenuCommand(subMenu, text))
                return id;
        }
        else
        {
            wchar_t label[300] = {};
            ::GetMenuStringW(menu, static_cast<UINT>(i), label, 300, MF_BYPOSITION);
            std::wstring name = label;
            std::erase(name, L'&');
            if (std::regex_search(name, text))
                return ::GetMenuItemID(menu, i);
        }
    return 0;
}


void printMessageText(HWND hwnd) //of a message box or a dialog of the app
{
    ::EnumChildWindows(hwnd, [](HWND child, LPARAM) -> BOOL
    {
        wchar_t text[2000] = {};
        ::SendMessageTimeoutW(child, WM_GETTEXT, 2000, reinterpret_cast<LPARAM>(text), SMTO_ABORTIFHUNG, 1000, nullptr);
        if (text[0])
            std::printf("      \"%s\"\n", toUtf8(text).c_str());
        return TRUE;
    }, 0);
}


bool savePng(const std::wstring& path, HBITMAP bitmap, HDC hdc, int width, int height)
{
    BITMAPINFO info = {};
    info.bmiHeader.biSize        = sizeof(info.bmiHeader);
    info.bmiHeader.biWidth       = width;
    info.bmiHeader.biHeight      = -height; //top-down
    info.bmiHeader.biPlanes      = 1;
    info.bmiHeader.biBitCount    = 32;
    info.bmiHeader.biCompression = BI_RGB;
    std::vector<unsigned char> bgra(static_cast<size_t>(width) * height * 4);
    if (::GetDIBits(hdc, bitmap, 0, height, bgra.data(), &info, DIB_RGB_COLORS) != height)
        return false;

    std::vector<unsigned char> raw;
    raw.reserve((static_cast<size_t>(width) * 3 + 1) * height);
    for (int y = 0; y < height; ++y)
    {
        raw.push_back(0); //filter: none
        for (int x = 0; x < width; ++x)
        {
            const unsigned char* p = &bgra[(static_cast<size_t>(y) * width + x) * 4];
            raw.insert(raw.end(), {p[2], p[1], p[0]});
        }
    }
    uLongf packedSize = ::compressBound(static_cast<uLong>(raw.size()));
    std::vector<unsigned char> packed(packedSize);
    if (::compress2(packed.data(), &packedSize, raw.data(), static_cast<uLong>(raw.size()), 9) != Z_OK)
        return false;

    std::string png = "\x89PNG\r\n\x1a\n";
    auto be32 = [](uint32_t n) { return std::string{static_cast<char>(n >> 24), static_cast<char>(n >> 16), static_cast<char>(n >> 8), static_cast<char>(n)}; };
    auto addChunk = [&](const std::string& type, const std::string& data)
    {
        const std::string body = type + data;
        png += be32(static_cast<uint32_t>(data.size())) + body + be32(static_cast<uint32_t>(::crc32(0, reinterpret_cast<const Bytef*>(body.data()), static_cast<uInt>(body.size()))));
    };
    addChunk("IHDR", be32(width) + be32(height) + std::string{8, 2, 0, 0, 0});
    addChunk("IDAT", std::string(reinterpret_cast<const char*>(packed.data()), packedSize));
    addChunk("IEND", "");

    FILE* file = ::_wfopen(path.c_str(), L"wb");
    if (!file)
        return false;
    const bool ok = std::fwrite(png.data(), 1, png.size(), file) == png.size();
    return std::fclose(file) == 0 && ok;
}


bool switchTheme(DWORD appsUseLightTheme, DWORD* oldValue)
{
    HKEY key = nullptr;
    if (::RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize", 0, nullptr, 0, KEY_READ | KEY_WRITE, nullptr, &key, nullptr) != ERROR_SUCCESS)
        return false;
    if (oldValue)
    {
        DWORD size = sizeof(*oldValue);
        if (::RegQueryValueExW(key, L"AppsUseLightTheme", nullptr, nullptr, reinterpret_cast<BYTE*>(oldValue), &size) != ERROR_SUCCESS)
            *oldValue = 1; //default
    }
    const bool ok = ::RegSetValueExW(key, L"AppsUseLightTheme", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&appsUseLightTheme), sizeof(appsUseLightTheme)) == ERROR_SUCCESS;
    ::RegCloseKey(key);
    ::SendMessageTimeoutW(HWND_BROADCAST, WM_SETTINGCHANGE, 0, reinterpret_cast<LPARAM>(L"ImmersiveColorSet"), SMTO_ABORTIFHUNG, 3000, nullptr); //as Windows does
    return ok;
}


std::vector<COLORREF> getPixels(HWND hwnd) //every 4th pixel in each direction
{
    RECT rect = {};
    ::GetWindowRect(hwnd, &rect);
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    const HBITMAP bitmap = ::CreateCompatibleBitmap(screen, rect.right - rect.left, rect.bottom - rect.top);
    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    ::PrintWindow(hwnd, memory, 2 /*PW_RENDERFULLCONTENT*/);
    std::vector<COLORREF> pixels;
    for (int y = 0; y < rect.bottom - rect.top; y += 4)
        for (int x = 0; x < rect.right - rect.left; x += 4)
            pixels.push_back(::GetPixel(memory, x, y));
    ::SelectObject(memory, old);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    return pixels;
}


bool createInvisibleSession(std::wstring& desktopPath) //handles stay open until the end of this program
{
    const HWINSTA stationOld = ::GetProcessWindowStation();
    const HWINSTA station = ::CreateWindowStationW(nullptr, 0, GENERIC_ALL, nullptr);
    if (!station || !::SetProcessWindowStation(station))
        return false;
    const HDESK desktop = ::CreateDesktopW(L"default", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    ::SetProcessWindowStation(stationOld);

    wchar_t name[300] = {};
    if (!desktop || !::GetUserObjectInformationW(station, UOI_NAME, name, sizeof(name), nullptr))
        return false;
    desktopPath = std::wstring(name) + L"\\default";
    return true;
}


void takeScreenshot(const std::wstring& path, HWND hwnd /*null: the whole screen*/)
{
    int x = ::GetSystemMetrics(SM_XVIRTUALSCREEN), y = ::GetSystemMetrics(SM_YVIRTUALSCREEN);
    int width = ::GetSystemMetrics(SM_CXVIRTUALSCREEN), height = ::GetSystemMetrics(SM_CYVIRTUALSCREEN);
    if (hwnd)
    {
        RECT rect = {};
        ::GetWindowRect(hwnd, &rect);
        x = y = 0;
        width  = rect.right - rect.left;
        height = rect.bottom - rect.top;
    }
    const HDC screen = ::GetDC(nullptr);
    const HDC memory = ::CreateCompatibleDC(screen);
    const HBITMAP bitmap = ::CreateCompatibleBitmap(screen, width, height);
    const HGDIOBJ old = ::SelectObject(memory, bitmap);
    const bool drawn = hwnd ? ::PrintWindow(hwnd, memory, 2 /*PW_RENDERFULLCONTENT*/) != 0 : ::BitBlt(memory, 0, 0, width, height, screen, x, y, SRCCOPY | CAPTUREBLT) != 0;
    ::SelectObject(memory, old);
    const bool saved = drawn && savePng(path, bitmap, screen, width, height);
    ::DeleteObject(bitmap);
    ::DeleteDC(memory);
    ::ReleaseDC(nullptr, screen);
    std::printf("   screenshot %s: %s, %dx%d\n", toUtf8(path).c_str(), saved ? "ok" : "failed", width, height);
}
}


int wmain(int argc, wchar_t* argv[])
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    ::SetProcessDPIAware(); //real pixels in screenshots

    int timeoutSec = 60;
    bool expectWindow = true, minimize = false, themeSwitch = false, invisibleSession = false, expectMessageBox = false;
    DWORD exitCodeExpected = 0;
    std::wstring screenshot, command;
    int i = 1;
    for (; i < argc && argv[i][0] == L'-'; ++i)
        if (const std::wstring opt = argv[i]; opt == L"--timeout" && i + 1 < argc)
            timeoutSec = ::_wtoi(argv[++i]);
        else if (opt == L"--screenshot" && i + 1 < argc)
            screenshot = argv[++i];
        else if (opt == L"--command" && i + 1 < argc)
            command = argv[++i];
        else if (opt == L"--no-window")
            expectWindow = false;
        else if (opt == L"--exit-code" && i + 1 < argc)
            exitCodeExpected = static_cast<DWORD>(::_wtoi(argv[++i]));
        else if (opt == L"--message-box")
            expectMessageBox = true;
        else if (opt == L"--invisible-session")
            invisibleSession = true;
        else if (opt == L"--minimize")
            minimize = true;
        else if (opt == L"--switch-theme")
            themeSwitch = true;
        else
            break;
    if (argc - i < 2)
    {
        std::printf("usage: windows-start-check.exe [<option>...] <title regex> <app.exe> [<argument>...]\n");
        return 2;
    }
    const std::wregex titleRegex(argv[i++]);
    const std::wstring exePath = argv[i];
    std::wstring cmdLine;
    for (; i < argc; ++i)
        cmdLine += (cmdLine.empty() ? L"" : L" ") + quoteArg(argv[i]);

    STARTUPINFOW startupInfo = {};
    startupInfo.cb = sizeof(startupInfo);
    std::wstring desktopPath;
    if (invisibleSession)
    {
        if (!createInvisibleSession(desktopPath))
        {
            std::printf("FAILED: cannot create a window station, error %lu\n", ::GetLastError());
            return 1;
        }
        startupInfo.lpDesktop = desktopPath.data();
    }
    PROCESS_INFORMATION process = {};
    std::printf("== %s\n", toUtf8(cmdLine).c_str());
    //like a start from File Explorer: neither the app nor its parent process has a console to write errors to => message box, which this check sees
    if (::GetFileType(::GetStdHandle(STD_OUTPUT_HANDLE)) != FILE_TYPE_CHAR) //our own output goes into a pipe or file, as in CI
        ::FreeConsole();
    if (!::CreateProcessW(exePath.c_str(), cmdLine.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &startupInfo, &process))
    {
        std::printf("FAILED: cannot start the app, error %lu\n", ::GetLastError());
        return 1;
    }

    auto listWindows = [&](const std::vector<Window>& windows)
    {
        for (const Window& win : windows)
            std::printf("   window \"%s\", class %s, %ldx%ld\n", toUtf8(win.title).c_str(), toUtf8(win.className).c_str(), win.rect.right - win.rect.left, win.rect.bottom - win.rect.top);
    };
    auto shoot = [&](const std::vector<Window>& windows)
    {
        if (screenshot.empty())
            return;
        takeScreenshot(screenshot + L"-screen.png", nullptr);
        for (size_t n = 0; n < windows.size() && n < 5; ++n)
            takeScreenshot(screenshot + L"-window" + std::to_wstring(n + 1) + L".png", windows[n].hwnd);
    };
    auto fail = [&](const std::string& reason)
    {
        std::printf("FAILED: %s\n", reason.c_str());
        const std::vector<Window> windows = getWindows(process.dwProcessId);
        listWindows(windows);
        for (const Window& win : windows)
            if (looksLikeError(win))
                printMessageText(win.hwnd);
        if (::WaitForSingleObject(process.hProcess, 0) == WAIT_TIMEOUT)
        {
            shoot(windows);
            ::TerminateProcess(process.hProcess, 1);
            ::WaitForSingleObject(process.hProcess, 5000);
        }
        return 1;
    };
    auto exitCodeText = [&]
    {
        DWORD exitCode = 0;
        ::GetExitCodeProcess(process.hProcess, &exitCode);
        char buf[40];
        std::snprintf(buf, sizeof(buf), "%ld (0x%08lx)", static_cast<long>(exitCode), exitCode);
        return std::string(buf);
    };

    HWND mainWindow = nullptr;
    bool messageBoxSeen = false;
    for (int poll = 0;; ++poll)
    {
        const bool ended = ::WaitForSingleObject(process.hProcess, 250) == WAIT_OBJECT_0;
        if (ended)
        {
            if (!expectWindow)
                break;
            return fail("the app ended before it showed its window, exit code " + exitCodeText());
        }
        const std::vector<Window> windows = getWindows(process.dwProcessId);
        if (const auto it = std::find_if(windows.begin(), windows.end(), looksLikeError); it != windows.end())
        {
            if (!expectMessageBox)
                return fail("the app shows an error");
            if (!messageBoxSeen)
            {
                messageBoxSeen = true;
                ::Sleep(500);
                std::printf("   message box:\n");
                listWindows(windows);
                printMessageText(it->hwnd);
                shoot(windows);
            }
            ::PostMessageW(it->hwnd, WM_CLOSE, 0, 0);
        }
        if (expectWindow)
            for (const Window& win : windows)
                if (std::regex_search(win.title, titleRegex))
                    mainWindow = win.hwnd;
        if (mainWindow)
            break;
        if (poll > timeoutSec * 4)
            return fail(expectWindow ? "no window with the expected title" : "the app does not end");
    }

    if (mainWindow)
    {
        ::Sleep(3000); //an error popup may follow
        if (::WaitForSingleObject(process.hProcess, 0) == WAIT_OBJECT_0)
            return fail("the app ended by itself, exit code " + exitCodeText());
        std::vector<Window> windows = getWindows(process.dwProcessId);
        if (std::any_of(windows.begin(), windows.end(), looksLikeError))
            return fail("the app shows an error");

        if (!command.empty())
        {
            const HMENU menu = ::GetMenu(mainWindow);
            const UINT id = menu ? findMenuCommand(menu, std::wregex(command)) : 0;
            if (id == 0)
                return fail("no menu item " + toUtf8(command));
            ::PostMessageW(mainWindow, WM_COMMAND, MAKEWPARAM(id, 0), 0);
            for (int poll = 0; poll < 40 && windows.size() < 2; ++poll)
            {
                ::Sleep(250);
                windows = getWindows(process.dwProcessId);
            }
            if (windows.size() < 2)
                return fail("no dialog after the menu item " + toUtf8(command));
            for (int poll = 0, stable = 0; poll < 40 && stable < 6; ++poll) //until it has its final size: 1.5 s without a change
            {
                const RECT before = windows[0].rect;
                ::Sleep(250);
                windows = getWindows(process.dwProcessId);
                if (windows.empty())
                    break;
                stable = ::EqualRect(&before, &windows[0].rect) ? stable + 1 : 0;
            }
        }
        listWindows(windows);
        shoot(windows);
        if (std::any_of(windows.begin(), windows.end(), hasErrorTitle))
            return fail("an error instead of the dialog");

        if (minimize)
        {
            const auto itDialog = std::find_if(windows.begin(), windows.end(), [&](const Window& win) { return win.hwnd != mainWindow; });
            if (itDialog == windows.end())
                return fail("no dialog to minimize");
            const HWND dialog = itDialog->hwnd;
            auto waitForIconic = [&](bool iconic)
            {
                for (int poll = 0; poll < 40 && (::IsIconic(mainWindow) != 0) != iconic; ++poll)
                    ::Sleep(250);
                return (::IsIconic(mainWindow) != 0) == iconic;
            };
            ::PostMessageW(dialog, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            if (!waitForIconic(true))
                return fail("the main window is not minimized with the dialog");
            ::PostMessageW(dialog, WM_SYSCOMMAND, SC_RESTORE, 0);
            if (!waitForIconic(false))
                return fail("the main window is not restored with the dialog");
            std::printf("   minimized and restored with the dialog\n");

            //the taskbar button belongs to the main window: a click on it restores that one, and a dialog that stays minimized would leave it disabled
            ::PostMessageW(dialog, WM_SYSCOMMAND, SC_MINIMIZE, 0);
            if (!waitForIconic(true))
                return fail("the main window is not minimized with the dialog, second time");
            ::Sleep(500);
            ::PostMessageW(mainWindow, WM_SYSCOMMAND, SC_RESTORE, 0);
            if (!waitForIconic(false))
                return fail("the main window can't be restored");
            for (int poll = 0; poll < 20 && (::IsIconic(dialog) || !::IsWindowVisible(dialog)); ++poll)
                ::Sleep(250);
            std::printf("   main window restored: dialog %s, %s\n", ::IsWindowVisible(dialog) ? "visible" : "hidden", ::IsIconic(dialog) ? "minimized" : "not minimized");
            if (::IsIconic(dialog) || !::IsWindowVisible(dialog))
                return fail("the dialog is not restored with the main window");
            ::Sleep(1000);
            windows = getWindows(process.dwProcessId);
        }
        if (themeSwitch)
        {
            const std::vector<COLORREF> before = getPixels(mainWindow);
            DWORD oldValue = 1;
            const bool switched = switchTheme(0, &oldValue);
            ::Sleep(3000);
            ::RedrawWindow(mainWindow, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME | RDW_ALLCHILDREN);
            ::Sleep(1000);
            const std::vector<COLORREF> after = getPixels(mainWindow);
            if (!screenshot.empty())
                takeScreenshot(screenshot + L"-switched-window1.png", mainWindow);
            switchTheme(oldValue, nullptr);
            if (!switched || oldValue != 1)
                return fail("cannot switch Windows from light to dark");

            size_t changed = before.size() == after.size() ? 0 : before.size();
            if (changed == 0)
                for (size_t n = 0; n < before.size(); ++n)
                    changed += before[n] != after[n];
            const double percent = before.empty() ? 100 : 100.0 * static_cast<double>(changed) / static_cast<double>(before.size());
            std::printf("   Windows switched to dark: %.1f%% of the main window's pixels changed\n", percent);
            if (percent > 5) //e.g. a caret, a focus rectangle
                return fail("the app mixes light and dark");
        }
        if (!command.empty())
        {
            for (int poll = 0; poll < 40 && windows.size() > 1; ++poll)
            {
                if (poll % 8 == 0) //again after 2 s: a dialog that is still starting ignores it
                    for (const Window& win : windows)
                        if (win.hwnd != mainWindow)
                            ::PostMessageW(win.hwnd, WM_CLOSE, 0, 0);
                ::Sleep(250);
                windows = getWindows(process.dwProcessId);
            }
            if (windows.size() != 1)
                return fail("the dialog does not close");
        }

        ::PostMessageW(mainWindow, WM_CLOSE, 0, 0);
        if (::WaitForSingleObject(process.hProcess, 20'000) != WAIT_OBJECT_0)
            return fail("the app does not end after its window was closed");
    }

    DWORD exitCode = 0;
    ::GetExitCodeProcess(process.hProcess, &exitCode);
    if (expectMessageBox && !messageBoxSeen)
        return fail("the app ended without a message box, exit code " + exitCodeText());
    if (exitCode != exitCodeExpected)
        return fail("exit code " + exitCodeText() + ", expected " + std::to_string(exitCodeExpected));
    std::printf("ok\n");
    return 0;
}
