// Test runner for the zen platform layer tests
//
// usage: zen_test [--root <folder>] [--list] [<test name>...]
//   --root: parent folder for the per-test temporary folders (default: the system temp folder); must exist
//   names:  run only these tests (default: all)
//
// Each test runs in a new folder "<root>/zen_test-<random>/<test name>", removed afterwards with everything in it.
// Tests registered with SANDBOX_TEST_CASE run only if ZEN_TEST_SANDBOX is set, as Tests/zen/run.sh does after pointing HOME,
// XDG_DATA_HOME etc. into a temporary folder; otherwise they are skipped with a message.

#include <cstdlib>
#include <random>
#include <thread>
#include "test.h"
#ifdef ZEN_WIN
    #include <corecrt_startup.h> //_configure_narrow_argv()
#endif

using namespace zentest;
namespace fs = std::filesystem;


namespace
{
//hidden mode for the command line round trip of escapeCommandArg() (test_windows.cpp): prints each argument as hex of its bytes, one per
//line, so that neither the console's code page nor blanks can change what the test compares
int printArgs(const std::vector<std::string>& args)
{
    for (const std::string& arg : args)
    {
        std::cout << "ARG ";
        for (const unsigned char c : arg)
            std::cout << "0123456789abcdef"[c >> 4] << "0123456789abcdef"[c & 15];
        std::cout << '\n';
    }
    return 0;
}


int runTests(const std::vector<std::string>& argv) //arguments as UTF-8, argv[0] is the program
{
    const size_t argc = argv.size();

    if (const char* markerPath = std::getenv("ZEN_TEST_MARKER")) //for windowsOpenItem: a program that only shows that it was started
    {
        std::ofstream(toPath(Zstring(markerPath))) << "started";
        return 0;
    }

    if (argc >= 2 && argv[1] == "--print-args")
        return printArgs({argv.begin() + 2, argv.end()});

    if (argc >= 3 && argv[1] == "--write-args") //the same for startProcess(): into a file, complete once it has its final name
    {
        const fs::path filePath = toPath(Zstring(argv[2]));
        {
            std::ofstream file(fs::path(filePath) += ".tmp", std::ios::binary);
            for (size_t i = 3; i < argc; ++i)
                file << argv[i] << '\0';
        }
        fs::rename(fs::path(filePath) += ".tmp", filePath);
        return 0;
    }

    fs::path rootPath = fs::temp_directory_path();
    std::vector<std::string> selected;
    bool listOnly = false;

    for (size_t i = 1; i < argc; ++i)
    {
        const std::string arg = argv[i];
        if (arg == "--root" && i + 1 < argc)
            rootPath = toPath(Zstring(argv[++i]));
        else if (arg == "--list")
            listOnly = true;
        else if (arg.starts_with("--"))
        {
            std::cerr << "unknown option: " << arg << '\n';
            return 2;
        }
        else
            selected.push_back(arg);
    }

    std::vector<TestCase> tests;
    for (const TestCase& tc : registry())
        if (selected.empty() || std::find(selected.begin(), selected.end(), tc.name) != selected.end())
            tests.push_back(tc);

    for (const std::string& name : selected)
        if (std::none_of(registry().begin(), registry().end(), [&](const TestCase& tc) { return name == tc.name; }))
        {
            std::cerr << "unknown test: " << name << '\n';
            return 2;
        }

    if (listOnly)
    {
        for (const TestCase& tc : tests)
            std::cout << tc.name << '\n';
        return 0;
    }

    //fresh base folder: fail instead of reusing an existing one
    const fs::path basePath = rootPath / ("zen_test-" + std::to_string(std::random_device()()));
    if (!fs::create_directory(basePath))
    {
        std::cerr << "folder already exists: " << basePath << '\n';
        return 2;
    }
    fs::path baseCanonical = fs::canonical(basePath); //tests compare paths: avoid symlinks in the temp folder path (e.g. /tmp => /private/tmp on macOS)
#ifdef ZEN_WIN
    //Windows: canonical() is GetFinalPathNameByHandleW(): "\\?\C:\..." (also long names for 8.3 short ones, e.g. RUNNER~1),
    //but zen's paths have no "\\?\" prefix (zen adds it at the Win32 call, toWinApiPath())
    //(done here, not with zen::fromWinApiPath(): zen_test_fallback links main.cpp without zen/file_path.cpp)
    if (std::wstring p = baseCanonical.wstring(); p.starts_with(LR"(\\?\UNC\)"))
        baseCanonical = LR"(\\)" + p.substr(8);
    else if (p.starts_with(LR"(\\?\)"))
        baseCanonical = p.substr(4);
#endif

    const bool inSandbox = std::getenv("ZEN_TEST_SANDBOX") != nullptr;
    size_t skippedCount = 0;

    for (const TestCase& tc : tests)
    {
        const int failuresBefore = failureCount;
        std::cout << "== " << tc.name << std::endl;

        if (tc.needsSandbox && !inSandbox)
        {
            std::cout << "   SKIPPED: needs the sandbox set up by Tests/zen/run.sh (ZEN_TEST_SANDBOX is not set)" << std::endl;
            ++skippedCount;
            continue;
        }

        const fs::path testPath = baseCanonical / tc.name;
        fs::create_directory(testPath);
        try
        {
            tc.fun(toZ(testPath));
        }
        catch (...)
        {
            reportFailure(tc.name, 0, "test aborted by " + describeCurrentException());
        }

        std::error_code ec;
        const fs::path testPathLong = toPath(toZ(testPath)); //Windows: "\\?\" prefix, for long names and names with trailing blanks or dots
        fs::permissions(testPathLong, fs::perms::owner_all, fs::perm_options::add, ec); //in case a test left it read-only
        //...and everything in it: remove_all() fails on read-only items on Windows (the read-only attribute), and on read-only folders
        std::error_code ecIt;
        for (auto it = fs::recursive_directory_iterator(testPathLong, ecIt); !ecIt && it != fs::recursive_directory_iterator(); it.increment(ecIt))
            if (std::error_code ecLink; !it->is_symlink(ecLink))
                fs::permissions(it->path(), fs::perms::owner_all, fs::perm_options::add, ec);
        ec.clear();
        removeAllForCleanup(testPathLong, ec);
        if (ec)
            reportFailure(tc.name, 0, "cannot remove test folder: " + ec.message());

        if (failureCount != failuresBefore)
            std::cout << "   " << failureCount - failuresBefore << " failure(s)" << std::endl;
    }

    std::error_code ec;
    fs::remove(basePath, ec);
#ifdef ZEN_WIN
    //Windows: a deleted item keeps its place in the folder while another process (virus scanner, disk management) still has it open
    for (int i = 0; ec && i < 50; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        fs::remove(basePath, ec);
    }
#endif
    if (ec)
    {
        std::string items;
        std::error_code ecIt;
        for (auto it = fs::directory_iterator(basePath, ecIt); !ecIt && it != fs::directory_iterator(); it.increment(ecIt))
            items += ' ' + zen::utfTo<std::string>(toZ(it->path().filename()));
        reportFailure("main", 0, "cannot remove base folder: " + ec.message() + "; still there:" + items);
    }

    //tests standing in for features not ported to this platform yet (NOT_PORTED_YET_TEST_CASE): fail unless explicitly allowed
    const char* allowNotPorted = std::getenv("ZEN_TEST_ALLOW_NOT_PORTED");
    const bool notPortedAllowed = allowNotPorted && std::string(allowNotPorted) == "1";
    for (const std::string& np : notPortedTests)
        if (notPortedAllowed)
            std::cout << "not ported yet (allowed by ZEN_TEST_ALLOW_NOT_PORTED=1): " << np << std::endl;
        else
            reportFailure("main", 0, "not ported yet: " + np + " (set ZEN_TEST_ALLOW_NOT_PORTED=1 while the port is in progress)");

    for (const std::string& wl : wineLimitations)
        std::cout << "not tested under Wine (Wine lacks it, Windows runs it): " << wl << std::endl;

    std::cout << "== zen tests: " << tests.size() - skippedCount - notPortedTests.size() << " test cases, " << checkCount << " checks, " <<
              failureCount << " failures, " << knownIssueCount << " known issues";
    if (skippedCount > 0)
        std::cout << ", " << skippedCount << " skipped (no sandbox)";
    if (!notPortedTests.empty())
        std::cout << ", " << notPortedTests.size() << " not ported yet";
    if (!wineLimitations.empty())
        std::cout << ", " << wineLimitations.size() << " parts skipped under Wine";
    std::cout << std::endl;
    return failureCount == 0 ? 0 : 1;
}
}


#ifdef ZEN_WIN
//Windows: wmain (linked with -municode): the arguments as UTF-16, converted to UTF-8 without loss; main()'s char arguments would be in
//the ANSI code page, which can't hold every name
int wmain(int argc, wchar_t* argv[])
{
    //--print-args for programs with main(char**): the arguments as the C runtime parses them from the ANSI command line
    if (argc >= 2 && std::wstring_view(argv[1]) == L"--print-ansi-args")
    {
        if (::_configure_narrow_argv(_crt_argv_unexpanded_arguments) != 0 || __argc < 2)
            return 1;
        return printArgs({__argv + 2, __argv + __argc});
    }

    std::vector<std::string> args;
    for (int i = 0; i < argc; ++i)
        args.push_back(zen::utfTo<std::string>(std::wstring_view(argv[i])));
    return runTests(args);
}
#else
int main(int argc, char* argv[])
{
    return runTests(std::vector<std::string>(argv, argv + argc));
}
#endif
