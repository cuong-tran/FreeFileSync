// Error paths: items the sync cannot read are reported through the callback, and the sync goes on with the rest without
// deleting or damaging what it could not read. Skipped as root, which reads everything.

#include <zen/build_info.h>
#ifdef ZEN_WIN
    #include <zen/scope_guard.h>
    #include <zen/win.h>
#endif
#include "sync_test.h"

using namespace zen;
using namespace fff;
using namespace zentest;
using namespace synctest;
namespace fs = std::filesystem;


#ifdef ZEN_WIN
namespace
{
//a folder opened with this privilege can be read whatever its access control list says. Windows gives it to administrators, but disabled;
//Git Bash (MSYS) enables it for itself, and the programs it starts inherit that
void disableBackupPrivilege()
{
    HANDLE hToken = nullptr;
    CHECK(::OpenProcessToken(::GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &hToken));
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hToken));

    TOKEN_PRIVILEGES privileges = {.PrivilegeCount = 1}; //Attributes == 0: disabled
    CHECK(::LookupPrivilegeValueW(nullptr, L"SeBackupPrivilege", &privileges.Privileges[0].Luid));
    CHECK(::AdjustTokenPrivileges(hToken, FALSE /*DisableAllPrivileges*/, &privileges, 0, nullptr, nullptr)); //also if the user doesn't have it
}
}
#endif


TEST_CASE(syncUnreadableItems)
{
#ifdef ZEN_WIN //administrators can't read either what an access control list denies them, except with the backup privilege
    if (wineLacks("denied access (icacls /deny)"))
        return;
    disableBackupPrivilege();
#else
    if (runningAsRoot())
    {
        std::cout << "   SKIPPED: running as root (permissions do not stop root from reading)" << std::endl;
        return;
    }
#endif
    const auto setReadable = [](const Zstring& path, bool readable)
    {
#ifdef ZEN_WIN //there are no mode bits: deny everyone (SID S-1-1-0) to read the file or list the folder
        runShell("icacls " + escapeCommandArg(path) + (readable ? " /remove:d *S-1-1-0" : " /deny *S-1-1-0:(RD)")); //throw SysError
#else
        fs::permissions(toPath(path), readable ? fs::perms::owner_all : fs::perms::none, fs::perm_options::replace);
#endif
    };
    const time_t t0 = timeBase();
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeTree(left,
    {
        {"readable.txt",            {Entry::Type::file, "fine", t0}},
        {"unreadable.txt",          {Entry::Type::file, "new version nobody can read", t0 + TIME_STEP}},
        {"unreadable folder",       {Entry::Type::folder}},
        {"unreadable folder/x.txt", {Entry::Type::file, "hidden", t0}},
        {"sub/after.txt",           {Entry::Type::file, "synced after the errors", t0}},
    });
    makeTree(right,
    {
        {"unreadable.txt",          {Entry::Type::file, "old version", t0}},
        {"unreadable folder",       {Entry::Type::folder}},
        {"unreadable folder/y.txt", {Entry::Type::file, "must not be deleted", t0}},
    });
    setReadable(itemPath(left, "unreadable.txt"),    false);
    setReadable(itemPath(left, "unreadable folder"), false);

    const RunResult res = runSync({.left = left, .right = right});

    //both reported: the folder while scanning, the file while copying
    CHECK_EQUAL(res.errors.size(), 2u);
    CHECK(std::any_of(res.errors.begin(), res.errors.end(), [](const std::string& e) { return contains(e, "unreadable folder"); }));
    CHECK(std::any_of(res.errors.begin(), res.errors.end(), [](const std::string& e) { return contains(e, "unreadable.txt"); }));
    if (res.errors.size() != 2)
        std::cerr << res.toString();

    setReadable(itemPath(left, "unreadable.txt"),    true);
    setReadable(itemPath(left, "unreadable folder"), true);

    CHECK_TREES_EQUAL(readTree(right), (Tree
    {
        {"readable.txt",            {Entry::Type::file, "fine", t0}},
        {"unreadable.txt",          {Entry::Type::file, "old version", t0}},           //failed copy: the old version is intact (fail-safe copy)
        {"unreadable folder",       {Entry::Type::folder}},
        {"unreadable folder/y.txt", {Entry::Type::file, "must not be deleted", t0}},   //not scanned on the left: nothing deleted below it
        {"sub",                     {Entry::Type::folder}},
        {"sub/after.txt",           {Entry::Type::file, "synced after the errors", t0}},
    }));
}
