// Minimal test harness for Tests/zen: CHECK-style macros that count failures and print file/line, no framework.
//
// - TEST_CASE(name) { ... } registers a test; it runs in a fresh, empty folder "testDir" (Zstring, absolute path) that is removed afterwards
// - SANDBOX_TEST_CASE(name): same, for tests that depend on the environment run.sh sets up (HOME/XDG_DATA_HOME in a sandbox, ZEN_TEST_* variables);
//   skipped unless ZEN_TEST_SANDBOX is set, so running zen_test directly can't e.g. move files into the user's real recycle bin
// - CHECK(cond), CHECK_EQUAL(a, b): count a failure and continue
// - CHECK_THROWS(E, statement...): statement must throw E (or a type derived from E)
// - CHECK_THROWS_NOT(E, NotE, statement...): statement must throw E, but not the more specific NotE (e.g. FileError, but not ErrorTargetExisting)
// - KNOWN_ISSUE(cond, note): documents an upstream bug: a failing cond is reported but not counted as failure;
//   a cond that holds (the bug no longer reproduces) is a failure, so stale markers get noticed
// - NOT_PORTED_YET_TEST_CASE(name, feature): stands in for a test whose zen feature has no implementation on this platform yet
//   (#if'ed per platform around the real TEST_CASE); counted and listed at the end, and the run fails because of it unless
//   ZEN_TEST_ALLOW_NOT_PORTED=1 is set. Only for features a porting step has still to deliver, never to hide a failing test.
// - wineLacks(feature): Windows only: true under Wine for a Windows feature Wine doesn't implement (the test skips that part;
//   counted and listed at the end); false on real Windows, where the part must pass. Never for zen bugs.
//
// Test code must stay portable: use std::filesystem or zen APIs only, and branch on ZEN_LINUX/ZEN_MAC/ZEN_WIN (zen/build_info.h)
// where the expected behavior legitimately differs, with a comment.
#pragma once

#include <algorithm> //std::replace
#include <chrono>
#include <cstdlib> //getenv
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <system_error>
#include <thread>
#include <vector>
#include <zen/build_info.h>
#include <zen/file_error.h>
#include <zen/file_path.h>
#include <zen/sys_version.h> //Wine detection: getOsVersion()


namespace zentest
{
using TestFunction = void (*)(const Zstring& testDir);

struct TestCase
{
    const char* name;
    TestFunction fun;
    bool needsSandbox;
};

inline std::vector<TestCase>& registry()
{
    static std::vector<TestCase> tests;
    return tests;
}

struct Registrar
{
    Registrar(const char* name, TestFunction fun, bool needsSandbox) { registry().push_back({name, fun, needsSandbox}); }
};

inline int checkCount      = 0;
inline int failureCount    = 0;
inline int knownIssueCount = 0;
inline std::vector<std::string> notPortedTests; //"<test>: <feature>"
inline std::vector<std::string> wineLimitations; //Windows features a test skipped under Wine


inline void reportFailure(const char* file, int line, const std::string& what)
{
    ++failureCount;
    std::cerr << file << ':' << line << ": FAILED: " << what << std::endl;
}


//describe the exception currently being handled (call inside a catch block only)
inline std::string describeCurrentException()
{
    try { throw; }
    catch (const zen::FileError& e) { return "FileError: " + zen::utfTo<std::string>(e.toString()); }
    catch (const zen::SysError&  e) { return "SysError: "  + zen::utfTo<std::string>(e.toString()); }
    catch (const std::exception& e) { return std::string("std::exception: ") + e.what(); }
    catch (...)                     { return "unknown exception"; }
}

//------------------------------------------------------------------------------------------
inline std::string toPrintable(bool b) { return b ? "true" : "false"; }
inline std::string toPrintable(const std::string&  str) { return '"' + str + '"'; }
inline std::string toPrintable(const Zstring&      str) { return '"' + zen::utfTo<std::string>(str) + '"'; }
inline std::string toPrintable(const std::wstring& str) { return '"' + zen::utfTo<std::string>(str) + '"'; }
inline std::string toPrintable(const char*         str) { return '"' + std::string(str) + '"'; }
template <size_t N>
std::string toPrintable(const char (&str)[N]) { return toPrintable(static_cast<const char*>(str)); }

template <class T>
std::string toPrintable(const T& val)
{
    if constexpr (std::is_enum_v<T>)
        return "enum(" + std::to_string(static_cast<long long>(val)) + ')';
    else if constexpr (std::is_arithmetic_v<T>)
        return std::to_string(val);
    else
        return "<value>";
}

template <class T>
std::string toPrintable(const std::optional<T>& val) { return val ? toPrintable(*val) : "nullopt"; }

//------------------------------------------------------------------------------------------
//helpers independent from the zen code under test (std::filesystem), to cross-check its results

inline std::filesystem::path toPath(const Zstring& str) //Zstring is UTF-8 on all platforms
{
#ifdef ZEN_WIN
    /*  Windows: absolute paths with the "\\?\" prefix, as zen passes them to Win32 (toWinApiPath()): without it Win32 cuts trailing
        blanks and dots from names and stops at MAX_PATH, so the cross-check would look at another item than zen. Done here
        instead of calling toWinApiPath(): zen_test_fallback links the test runner without zen/file_path.cpp  */
    std::wstring pathW = std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(str.c_str()), str.size())).wstring();
    const bool drivePath = pathW.size() >= 3 && pathW[1] == L':' && (pathW[2] == L'\\' || pathW[2] == L'/');
    const bool uncPath   = pathW.size() >= 3 && pathW[0] == L'\\' && pathW[1] == L'\\' && pathW[2] != L'?' && pathW[2] != L'.';
    if (drivePath || uncPath)
    {
        std::replace(pathW.begin(), pathW.end(), L'/', L'\\');
        if (!pathW.contains(L"\\.\\") && !pathW.contains(L"\\..\\") && !pathW.ends_with(L"\\.") && !pathW.ends_with(L"\\.."))
            pathW = drivePath ? LR"(\\?\)" + pathW : LR"(\\?\UNC\)" + pathW.substr(2);
    }
    return std::filesystem::path(pathW);
#else
    return std::filesystem::path(std::u8string(reinterpret_cast<const char8_t*>(str.c_str()), str.size()));
#endif
}

inline Zstring toZ(const std::filesystem::path& path)
{
    std::u8string str = path.u8string();
#ifdef ZEN_WIN //zen's paths have no "\\?\" prefix (see toPath())
    if (str.starts_with(u8R"(\\?\UNC\)"))
        str = u8R"(\\)" + str.substr(8);
    else if (str.starts_with(u8R"(\\?\)") && str.size() >= 6 && str[5] == u8':')
        str.erase(0, 4);
#endif
    return Zstring(reinterpret_cast<const char*>(str.data()), str.size());
}

//Windows only: a Windows feature Wine (9.0, the CI's second Windows device) doesn't implement: e.g. CreateSymbolicLinkW() is a
//stub that reports success and creates nothing. Under Wine the caller skips that part of the test (listed at the end); on
//Windows this returns false, so the part runs and must pass
inline bool wineLacks([[maybe_unused]] const std::string& feature)
{
#ifdef ZEN_WIN
    static const bool onWine = zen::contains(zen::getOsVersion().osName, L"(Wine "); //sys_version.cpp names Wine and its version
    if (onWine)
    {
        wineLimitations.push_back(feature);
        std::cout << "   SKIPPED under Wine: " << feature << std::endl;
        return true;
    }
#endif
    return false;
}

inline void writeFile(const Zstring& filePath, const std::string& content)
{
    std::ofstream out(toPath(filePath), std::ios::binary | std::ios::trunc);
    out.write(content.data(), content.size());
    if (!out.good())
        throw std::runtime_error("test setup: cannot write " + zen::utfTo<std::string>(filePath));
}

inline std::string readFile(const Zstring& filePath)
{
    std::ifstream in(toPath(filePath), std::ios::binary);
    if (!in.good())
        throw std::runtime_error("test setup: cannot read " + zen::utfTo<std::string>(filePath));
    std::ostringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

inline bool pathExists(const Zstring& itemPath) //does not follow symlinks
{
    std::error_code ec;
    return std::filesystem::exists(std::filesystem::symlink_status(toPath(itemPath), ec));
}

/*  the cleanup after a test. Windows: a deleted item keeps its place in the folder, and a program file can't be deleted, while another process still has
    it open: a virus scanner, or a test program that is just ending => try again for some seconds. An item that our own code keeps open stays, and fails */
inline void removeAllForCleanup(const std::filesystem::path& itemPath, std::error_code& ec)
{
    std::filesystem::remove_all(itemPath, ec);
#ifdef ZEN_WIN
    for (int i = 0; ec && i < 50; ++i)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        std::filesystem::remove_all(itemPath, ec);
    }
#endif
}


inline time_t getModTime(const Zstring& itemPath) //follows symlinks
{
    const std::filesystem::file_time_type ft = std::filesystem::last_write_time(toPath(itemPath));
    return std::chrono::system_clock::to_time_t(std::chrono::time_point_cast<std::chrono::system_clock::duration>(std::chrono::file_clock::to_sys(ft)));
}

//"a/b/c" => path with native separators
inline Zstring nativeRelPath(Zstring relPath)
{
    for (Zchar& c : relPath)
        if (c == Zstr('/'))
            c = zen::FILE_NAME_SEPARATOR;
    return relPath;
}

#ifdef ZEN_WIN
//Windows recycle bin: an item is moved to "$R<id>.ext", its old path is in "$I<id>.ext" beside it. Delete the latter after the former
inline void removeTrashInfo(const Zstring& trashPath)
{
    const Zstring trashName = zen::getItemName(trashPath);
    const Zstring infoPath = zen::beforeLast(trashPath, zen::FILE_NAME_SEPARATOR, zen::IfNotFoundReturn::none) + "\\$I" + Zstring(trashName.begin() + 2, trashName.end());
    std::error_code ec;
    if (!zen::startsWith(trashName, "$R") || !std::filesystem::remove(toPath(infoPath), ec))
        reportFailure(__FILE__, __LINE__, "can't remove from the recycle bin: " + toPrintable(infoPath));
}
#endif

//macOS: a test that moves items into the user's real trash (it can't be redirected) calls this with each path an item may end up
//at, before moving it. With FFS_TEST_TRASH_LOG set (the self-hosted CI runner: .github/build/mac-runner.sh), the path is appended
//to that file, so that the job's cleanup can delete what a cancelled or crashed run left in the trash. Names must start with
//"zen_test " or "sync_test ": the cleanup deletes nothing else.
inline void noteTrashPath(const Zstring& trashPath)
{
    if (const char* log = std::getenv("FFS_TEST_TRASH_LOG"); log && *log)
    {
        std::ofstream out(log, std::ios::app);
        out << zen::utfTo<std::string>(trashPath) << '\n';
    }
}
}


#define ZEN_TEST_CASE_IMPL(name, needsSandbox)                                  \
    static void name(const Zstring& testDir);                                   \
    static const zentest::Registrar name##Registrar(#name, name, needsSandbox); \
    static void name([[maybe_unused]] const Zstring& testDir)

#define TEST_CASE(name)         ZEN_TEST_CASE_IMPL(name, false)
#define SANDBOX_TEST_CASE(name) ZEN_TEST_CASE_IMPL(name, true)

#define NOT_PORTED_YET_TEST_CASE(name, feature)                                 \
    ZEN_TEST_CASE_IMPL(name, false)                                             \
    {                                                                           \
        zentest::notPortedTests.push_back(std::string(#name ": ") + (feature)); \
        std::cout << "   NOT PORTED YET: " << (feature) << std::endl;          \
    }

#define CHECK(...) /*variadic: conditions may contain commas*/                 \
    do {                                                                        \
        ++zentest::checkCount;                                                  \
        if (!(__VA_ARGS__))                                                     \
            zentest::reportFailure(__FILE__, __LINE__, #__VA_ARGS__);           \
    } while (false)

#define CHECK_EQUAL(a, b)                                                       \
    do {                                                                        \
        ++zentest::checkCount;                                                  \
        const auto& valA_ = (a);                                                \
        const auto& valB_ = (b);                                                \
        if (!(valA_ == valB_))                                                  \
            zentest::reportFailure(__FILE__, __LINE__, #a " == " #b ": " +      \
                                   zentest::toPrintable(valA_) + " != " + zentest::toPrintable(valB_)); \
    } while (false)

#define CHECK_THROWS(E, ...)                                                    \
    do {                                                                        \
        ++zentest::checkCount;                                                  \
        try                                                                     \
        {                                                                       \
            __VA_ARGS__;                                                        \
            zentest::reportFailure(__FILE__, __LINE__, "no " #E " thrown by: " #__VA_ARGS__); \
        }                                                                       \
        catch (const E&) {}                                                     \
        catch (...) { zentest::reportFailure(__FILE__, __LINE__, "expected " #E ", got " + zentest::describeCurrentException() + " from: " #__VA_ARGS__); } \
    } while (false)

#define CHECK_THROWS_NOT(E, NotE, ...)                                          \
    do {                                                                        \
        ++zentest::checkCount;                                                  \
        try                                                                     \
        {                                                                       \
            __VA_ARGS__;                                                        \
            zentest::reportFailure(__FILE__, __LINE__, "no " #E " thrown by: " #__VA_ARGS__); \
        }                                                                       \
        catch (const NotE&) { zentest::reportFailure(__FILE__, __LINE__, "expected " #E ", got the more specific " #NotE " from: " #__VA_ARGS__); } \
        catch (const E&) {}                                                     \
        catch (...) { zentest::reportFailure(__FILE__, __LINE__, "expected " #E ", got " + zentest::describeCurrentException() + " from: " #__VA_ARGS__); } \
    } while (false)

#define CHECK_NO_THROW(...)                                                     \
    do {                                                                        \
        ++zentest::checkCount;                                                  \
        try { __VA_ARGS__; }                                                    \
        catch (...) { zentest::reportFailure(__FILE__, __LINE__, "unexpected " + zentest::describeCurrentException() + " from: " #__VA_ARGS__); } \
    } while (false)

#define KNOWN_ISSUE(cond, note)                                                 \
    do {                                                                        \
        if (!(cond))                                                            \
        {                                                                       \
            ++zentest::knownIssueCount;                                         \
            std::cerr << __FILE__ << ':' << __LINE__ << ": KNOWN ISSUE: " #cond " (" << (note) << ')' << std::endl; \
        }                                                                       \
        else                                                                    \
            zentest::reportFailure(__FILE__, __LINE__, "known issue no longer reproduces, update the test: " #cond); \
    } while (false)
