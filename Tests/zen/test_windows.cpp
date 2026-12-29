// Windows-only behavior of zen: the Win32 path helper, read-only items, attributes, junctions, names Windows allows but UTF-8 can't
// hold, escapeCommandArg() through cmd.exe, and what is special about the directory watcher and the recycle bin on Windows. Other platforms have no counterpart of these (their tests are elsewhere).
//
// Attributes are read and set with Windows' own "attrib", junctions created with "mklink /J" (through consoleExecute(), a zen API),
// so that the checks don't depend on the code under test.

#include <zen/build_info.h>
#ifdef ZEN_WIN
#include <atomic>
#include <condition_variable>
#include <cstdlib>
#include <map>
#include <mutex>
#include <set>
#include <thread>
#include <zen/file_access.h>
#include <zen/file_io.h>
#include <zen/file_traverser.h>
#include <zen/format_unit.h>
#include <zen/extra_log.h>
#include <zen/process_exec.h>
#include <zen/recycler.h>
#include <zen/resolve_path.h>
#include <zen/resolve_path_win.h>
#include <zen/scope_guard.h>
#include <zen/shutdown.h>
#include <zen/symlink_target.h>
#include <zen/sys_info.h>
#include <zen/win.h>
#include <shellapi.h> //ShellExecuteEx
#include <objbase.h> //CoInitializeEx, CoGetApartmentType
#include <shlobj.h>  //SHGetKnownFolderPath
#include <winioctl.h> //IOCTL_STORAGE_GET_DEVICE_NUMBER
#include <cfgmgr32.h> //CM_Query_And_Remove_SubTree
#include <virtdisk.h>
#include "test.h"
#include "watcher_helper.h"

using namespace zen;
using namespace zentest;
namespace fs = std::filesystem;


namespace
{
std::pair<int, Zstring> runCmd(const Zstring& cmdLine) //throw SysError
{
    return consoleExecute(cmdLine, 60'000); //throw SysError, SysErrorTimeOut
}

//the attribute letters "attrib" shows for an item (e.g. "A  SHR"), without the path
std::string getAttribLetters(const Zstring& itemPath) //throw SysError
{
    const auto [exitCode, output] = runCmd("attrib " + escapeCommandArg(itemPath)); //throw SysError
    if (exitCode != 0)
        throw SysError(L"attrib: exit code " + numberTo<std::wstring>(exitCode) + L": " + utfTo<std::wstring>(output));
    //"A    SH  R       C:\folder\file": letters in front of the path
    const std::string out = utfTo<std::string>(output);
    const size_t pathPos = out.find(utfTo<std::string>(itemPath).substr(0, 3)); //drive "C:\"
    if (pathPos == std::string::npos)
        throw SysError(L"attrib: unexpected output: " + utfTo<std::wstring>(output));
    return out.substr(0, pathPos);
}

void setAttribs(const Zstring& itemPath, const Zstring& flags) //throw SysError; e.g. "+r +h"
{
    if (const auto [exitCode, output] = runCmd("attrib " + flags + ' ' + escapeCommandArg(itemPath)); //throw SysError
        exitCode != 0)
        throw SysError(L"attrib " + utfTo<std::wstring>(flags) + L": exit code " + numberTo<std::wstring>(exitCode) + L": " + utfTo<std::wstring>(output));
}

bool hasAttrib(const Zstring& itemPath, char letter) { return contains(getAttribLetters(itemPath), letter); } //throw SysError
}


TEST_CASE(windowsApiPath)
{
    //absolute paths get the long path prefix; "/" becomes "\"
    CHECK_EQUAL(toWinApiPath("C:\\a\\b"),           std::wstring(LR"(\\?\C:\a\b)"));
    CHECK_EQUAL(toWinApiPath("C:\\"),               std::wstring(LR"(\\?\C:\)"));
    CHECK_EQUAL(toWinApiPath("C:/a/b"),             std::wstring(LR"(\\?\C:\a\b)"));
    CHECK_EQUAL(toWinApiPath("\\\\server\\share\\x"), std::wstring(LR"(\\?\UNC\server\share\x)"));
    CHECK_EQUAL(toWinApiPath("C:\\d\xC3\xA9j\xC3\xA0"), std::wstring(LR"(\\?\C:\d)") + L"\u00e9j\u00e0"); //UTF-8 => UTF-16
    //left to Win32: "." and ".." elements, relative paths, a drive-relative "C:foo", prefixed and device paths
    CHECK_EQUAL(toWinApiPath("C:\\a\\.\\b"),        std::wstring(LR"(C:\a\.\b)"));
    CHECK_EQUAL(toWinApiPath("C:\\a\\..\\b"),       std::wstring(LR"(C:\a\..\b)"));
    CHECK_EQUAL(toWinApiPath("C:\\a\\.."),          std::wstring(LR"(C:\a\..)"));
    CHECK_EQUAL(toWinApiPath("C:\\a\\...\\b"),      std::wstring(LR"(\\?\C:\a\...\b)")); //"..." is a name (with a prefix, Win32 doesn't cut it)
    CHECK_EQUAL(toWinApiPath("C:foo"),              std::wstring(L"C:foo"));
    CHECK_EQUAL(toWinApiPath("folder\\file"),       std::wstring(LR"(folder\file)"));
    CHECK_EQUAL(toWinApiPath("\\folder"),           std::wstring(LR"(\folder)"));
    CHECK_EQUAL(toWinApiPath("\\\\?\\C:\\x"),       std::wstring(LR"(\\?\C:\x)"));
    CHECK_EQUAL(toWinApiPath("\\\\.\\PhysicalDrive0"), std::wstring(LR"(\\.\PhysicalDrive0)"));
    CHECK_EQUAL(toWinApiPath(Zstring()),            std::wstring());

    CHECK_EQUAL(fromWinApiPath(LR"(\\?\C:\x\y)"),        Zstring("C:\\x\\y"));
    CHECK_EQUAL(fromWinApiPath(LR"(\\?\UNC\server\s\x)"), Zstring("\\\\server\\s\\x"));
    CHECK_EQUAL(fromWinApiPath(LR"(\\?\Volume{01234567-89ab-cdef-0123-456789abcdef}\x)"), Zstring("\\\\?\\Volume{01234567-89ab-cdef-0123-456789abcdef}\\x")); //no drive: kept
    CHECK_EQUAL(fromWinApiPath(LR"(C:\x)"),              Zstring("C:\\x"));
    CHECK_EQUAL(fromWinApiPath(L"C:\\\u65e5\u672c"),    Zstring("C:\\\xE6\x97\xA5\xE6\x9C\xAC"));

    //paths over MAX_PATH (260) through zen's file functions, without the application manifest's longPathAware
    Zstring deepPath = testDir;
    for (int i = 0; deepPath.size() < 400; ++i)
        deepPath = appendPath(deepPath, Zstring(40, static_cast<char>('a' + i)));
    const Zstring deepFile = appendPath(deepPath, "file.txt");
    CHECK_NO_THROW(createDirectoryIfMissingRecursion(deepPath));
    CHECK_NO_THROW(setFileContent(deepFile, "deep", nullptr));
    CHECK_EQUAL(getFileContent(deepFile, nullptr), std::string("deep"));
    CHECK_EQUAL(getItemType(deepFile), ItemType::file);
    CHECK_EQUAL(getFileSize(deepFile), static_cast<uint64_t>(4));
    CHECK_NO_THROW(setFileTime(deepFile, 1709213862, ProcSymlink::follow));
    size_t fileCount = 0;
    CHECK_NO_THROW(traverseFolder(deepPath, [&](const FileInfo& fi) { ++fileCount; CHECK_EQUAL(fi.modTime, static_cast<time_t>(1709213862)); }, nullptr, nullptr));
    CHECK_EQUAL(fileCount, static_cast<size_t>(1));
    CHECK_NO_THROW(removeDirectoryPlainRecursion(appendPath(testDir, Zstring(40, 'a'))));
    CHECK(!pathExists(appendPath(testDir, Zstring(40, 'a'))));

    //names Win32 would cut without the prefix: trailing dot and blank
    for (const Zstring& name : {Zstring("trailing dot."), Zstring("trailing blank ")})
    {
        const Zstring itemPath = appendPath(testDir, name);
        CHECK_NO_THROW(setFileContent(itemPath, "x", nullptr));
        CHECK(pathExists(itemPath));
        Zstring cutName = name; //what Win32 would make of it
        trim(cutName, TrimSide::right, [](char c) { return c == '.' || c == ' '; });
        CHECK(!pathExists(appendPath(testDir, cutName)));
        CHECK_NO_THROW(removeFilePlain(itemPath));
    }
}


TEST_CASE(windowsReadOnly)
{
    //removing read-only items: like unlink()/rmdir(), zen removes them (DeleteFile()/RemoveDirectory() alone refuse)
    const Zstring filePath = appendPath(testDir, "read-only file");
    writeFile(filePath, "x");
    CHECK_NO_THROW(setAttribs(filePath, "+r"));
    CHECK(hasAttrib(filePath, 'R'));
    CHECK_NO_THROW(removeFilePlain(filePath));
    CHECK(!pathExists(filePath));

    const Zstring dirPath = appendPath(testDir, "read-only folder");
    createDirectory(dirPath);
    CHECK_NO_THROW(setAttribs(dirPath, "+r"));
    if (!wineLacks("read-only folders (Wine: attrib +r keeps folders writable)"))
        CHECK(hasAttrib(dirPath, 'R'));
    CHECK_NO_THROW(removeDirectoryPlain(dirPath));
    CHECK(!pathExists(dirPath));

    //recursive removal of a tree with read-only items
    const Zstring treePath = appendPath(testDir, "tree");
    createDirectoryIfMissingRecursion(appendPath(treePath, "sub"));
    writeFile(appendPath(treePath, nativeRelPath("sub/file")), "x");
    CHECK_NO_THROW(setAttribs(appendPath(treePath, nativeRelPath("sub/file")), "+r"));
    CHECK_NO_THROW(setAttribs(appendPath(treePath, "sub"), "+r"));
    CHECK_NO_THROW(removeDirectoryPlainRecursion(treePath));
    CHECK(!pathExists(treePath));

    //replacing a read-only target (rename() does; setFileContent() saves through it): the target becomes the source, with its attributes
    const Zstring source = appendPath(testDir, "source");
    const Zstring target = appendPath(testDir, "target");
    writeFile(source, "new");
    writeFile(target, "old");
    CHECK_NO_THROW(setAttribs(target, "+r"));
    CHECK_THROWS(ErrorTargetExisting, moveAndRenameItem(source, target, false /*replaceExisting*/));
    CHECK(hasAttrib(target, 'R')); //unchanged
    CHECK_NO_THROW(moveAndRenameItem(source, target, true /*replaceExisting*/));
    CHECK_EQUAL(readFile(target), std::string("new"));
    CHECK(!hasAttrib(target, 'R'));
    CHECK_NO_THROW(setAttribs(target, "+r"));
    CHECK_NO_THROW(setFileContent(target, "saved", nullptr)); //through a temporary file and a replacing rename
    CHECK_EQUAL(readFile(target), std::string("saved"));

    //a missing source: fails at once, the target is not touched
    CHECK_NO_THROW(setAttribs(target, "+r"));
    CHECK_THROWS(FileError, moveAndRenameItem(appendPath(testDir, "missing"), target, true));
    CHECK(hasAttrib(target, 'R'));

    //a target that can't be replaced even without its read-only attribute, because it is open without delete sharing (std::ifstream):
    //moveAndRenameItem() removes the attribute, retries, fails again and puts it back
    writeFile(source, "newer");
    {
        std::ifstream holdOpen(toPath(target), std::ios::binary);
        CHECK(holdOpen.is_open());
        CHECK_THROWS_NOT(FileError, ErrorTargetExisting, moveAndRenameItem(source, target, true));
        CHECK(hasAttrib(target, 'R'));
    }
    CHECK_EQUAL(readFile(target), std::string("saved"));
    CHECK_EQUAL(readFile(source), std::string("newer"));
    CHECK_NO_THROW(moveAndRenameItem(source, target, true)); //closed: now it works
    CHECK_EQUAL(readFile(target), std::string("newer"));
    CHECK_NO_THROW(removeFilePlain(target));
}


TEST_CASE(windowsFileTime)
{
    //FILETIME: 100 ns since 1601-01-01; times outside of its range are clamped, and 0 ("leave unchanged" for SetFileTime()) is never used
    auto getTicks = [](time_t t) { const FileTimeNative ft = timetToNativeFileTime(t); return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime; };
    const time_t time1601 = -11'644'473'600;

    CHECK_EQUAL(getTicks(0), static_cast<uint64_t>(116'444'736'000'000'000));
    CHECK_EQUAL(getTicks(time1601 + 1), static_cast<uint64_t>(10'000'000));
    CHECK_EQUAL(getTicks(time1601),     static_cast<uint64_t>(10'000'000)); //exactly 1601: would be 0
    CHECK_EQUAL(getTicks(time1601 - 1), static_cast<uint64_t>(10'000'000));
    CHECK_EQUAL(getTicks(std::numeric_limits<time_t>::min()), static_cast<uint64_t>(10'000'000));
    const uint64_t maxTicks = getTicks(std::numeric_limits<time_t>::max());
    CHECK(maxTicks <= static_cast<uint64_t>(std::numeric_limits<int64_t>::max()));
    CHECK(maxTicks > static_cast<uint64_t>(std::numeric_limits<int64_t>::max()) - 10'000'000); //the last full second
    CHECK_EQUAL(getTicks(910'692'730'085), maxTicks);

    for (const time_t t : {time1601 + 1, static_cast<time_t>(-1), static_cast<time_t>(0), static_cast<time_t>(1709213862), static_cast<time_t>(910'692'730'085)})
        CHECK_EQUAL(nativeFileTimeToTimeT(timetToNativeFileTime(t)), t);
    CHECK_EQUAL(nativeFileTimeToTimeT({.dwLowDateTime = 9'999'999, .dwHighDateTime = 0}), time1601); //rounded down

    //on disk: a time before 1601 is written as the first valid second, not ignored
    const Zstring filePath = appendPath(testDir, "file");
    writeFile(filePath, "x");
    CHECK_NO_THROW(setFileTime(filePath, time1601 - 1000, ProcSymlink::follow));
    if (!wineLacks("file times before 1901 (Wine: limited by the host file system, ext4)"))
        traverseFolder(testDir, [&](const FileInfo& fi) { CHECK_EQUAL(fi.modTime, time1601 + 1); }, nullptr, nullptr);
}


TEST_CASE(windowsAttributes)
{
    //copyNewFile(): read-only, hidden, system and archive come along, like the mode bits on Linux and macOS
    const Zstring source = appendPath(testDir, "source");
    writeFile(source, "content");
    CHECK_NO_THROW(setAttribs(source, "+r +h"));
    const Zstring target = appendPath(testDir, "target");
    CHECK_NO_THROW(copyNewFile(source, target, nullptr));
    CHECK_EQUAL(readFile(target), std::string("content"));
    const bool readOnlyByHandle = !wineLacks("the read-only attribute in a file handle's information (Wine: GetFileInformationByHandle() leaves it out)");
    if (readOnlyByHandle)
        CHECK(hasAttrib(target, 'R'));
    CHECK(hasAttrib(target, 'H'));
    CHECK(getModTime(target) == getModTime(source));

    //copyItemPermissions(): the same attributes onto an existing item
    const Zstring plain = appendPath(testDir, "plain");
    writeFile(plain, "x");
    CHECK(!hasAttrib(plain, 'R'));
    CHECK_NO_THROW(copyItemPermissions(source, plain, ProcSymlink::follow));
    if (readOnlyByHandle)
        CHECK(hasAttrib(plain, 'R'));
    CHECK(hasAttrib(plain, 'H'));
    CHECK_NO_THROW(setAttribs(source, "-r -h"));
    CHECK_NO_THROW(copyItemPermissions(source, plain, ProcSymlink::follow)); //and removes them
    CHECK(!hasAttrib(plain, 'R'));
    CHECK(!hasAttrib(plain, 'H'));

    //copyDirectoryAttributes(): folders
    const Zstring sourceDir = appendPath(testDir, "sourceDir");
    const Zstring targetDir = appendPath(testDir, "targetDir");
    createDirectory(sourceDir);
    createDirectory(targetDir);
    CHECK_NO_THROW(setAttribs(sourceDir, "+h"));
    CHECK_NO_THROW(copyDirectoryAttributes(sourceDir, targetDir));
    CHECK(hasAttrib(targetDir, 'H'));
    CHECK(pathExists(targetDir));

    CHECK_NO_THROW(setAttribs(target, "-r"));
}


TEST_CASE(windowsJunctions)
{
    //junctions (NTFS mount points): read like symlinks, copied as junctions, never followed when removing
    const Zstring targetDir = appendPath(testDir, "target folder");
    createDirectory(targetDir);
    writeFile(appendPath(targetDir, "keep.txt"), "keep");

    const Zstring junction = appendPath(testDir, "junction");
    const auto [exitCode, output] = runCmd("mklink /J " + escapeCommandArg(junction) + ' ' + escapeCommandArg(targetDir)); //throw SysError
    if (exitCode != 0 || !pathExists(junction))
    {
        if (wineLacks("junctions (Wine: mklink /J)"))
            return;
        reportFailure(__FILE__, __LINE__, "mklink /J failed: " + utfTo<std::string>(output));
        return;
    }

    CHECK_EQUAL(getItemType(junction), ItemType::symlink);
    CHECK_EQUAL(getItemTypeIfExists(junction), std::optional<ItemType>(ItemType::symlink));
    const SymlinkRawContent content = getSymlinkRawContent(junction);
    CHECK(content.isJunction);
    CHECK_EQUAL(content.targetPath, targetDir);
    CHECK_EQUAL(getSymlinkResolvedPath(junction), targetDir);

    bool reported = false;
    traverseFolder(testDir, nullptr, nullptr, [&](const SymlinkInfo& si) { if (si.itemName == "junction") reported = true; });
    CHECK(reported);

    //copySymlink(): a junction again, to the same folder
    const Zstring junctionCopy = appendPath(testDir, "junction copy");
    CHECK_NO_THROW(copySymlink(junction, junctionCopy));
    CHECK_EQUAL(getItemType(junctionCopy), ItemType::symlink);
    CHECK(getSymlinkRawContent(junctionCopy).isJunction);
    CHECK_EQUAL(getSymlinkRawContent(junctionCopy).targetPath, targetDir);
    CHECK_EQUAL(readFile(appendPath(junctionCopy, "keep.txt")), std::string("keep"));

    //removal: the junction only, the folder it points to stays
    CHECK_NO_THROW(removeSymlinkPlain(junctionCopy));
    CHECK(!pathExists(junctionCopy));
    const Zstring tree = appendPath(testDir, "tree");
    createDirectory(tree);
    CHECK_NO_THROW(copySymlink(junction, appendPath(tree, "inner junction")));
    CHECK_NO_THROW(removeDirectoryPlainRecursion(tree));
    CHECK(!pathExists(tree));
    CHECK_NO_THROW(removeDirectoryPlainRecursion(junction)); //called on the junction: removes the junction
    CHECK(!pathExists(junction));
    CHECK_EQUAL(readFile(appendPath(targetDir, "keep.txt")), std::string("keep"));
}


TEST_CASE(windowsUnpairedSurrogate)
{
    //NTFS allows names with an unpaired UTF-16 surrogate, which UTF-8 can't hold: zen lists them with U+FFFD in its place, and every
    //access by that name fails with an error (nothing is accessed or copied silently under a wrong name). A known limitation.
    const std::wstring badName = std::wstring(L"bad") + static_cast<wchar_t>(0xD800) + L"name.txt";
    {
        std::ofstream out(toPath(testDir) / badName, std::ios::binary);
        out << "x";
    }
    if (!fs::exists(toPath(testDir) / badName))
    {
        if (wineLacks("names with an unpaired surrogate (Wine: can't create them on the host file system)"))
            return;
        reportFailure(__FILE__, __LINE__, "test setup: cannot create a name with an unpaired surrogate");
        return;
    }

    std::vector<Zstring> paths;
    CHECK_NO_THROW(traverseFolder(testDir, [&](const FileInfo& fi) { paths.push_back(fi.fullPath); }, nullptr, nullptr));
    CHECK_EQUAL(paths.size(), static_cast<size_t>(1));
    if (paths.size() == 1)
    {
        CHECK_EQUAL(getItemName(paths[0]), Zstring("bad\xEF\xBF\xBDname.txt")); //U+FFFD REPLACEMENT CHARACTER
        CHECK_THROWS(FileError, (void)getItemType(paths[0]));
        CHECK_THROWS(FileError, copyNewFile(paths[0], appendPath(testDir, "copy"), nullptr));
        CHECK(!pathExists(appendPath(testDir, "copy")));
    }
    fs::remove(toPath(testDir) / badName);
}


namespace
{
bool changeArrives(DirWatcher& watcher, DirWatcher::ChangeType type, const Zstring& itemPath) //throw FileError
{
    std::vector<DirWatcher::Change> backlog;
    std::vector<DirWatcher::Change> history;
    if (waitForChange(watcher, [&](const DirWatcher::Change& c) { return c.type == type && c.itemPath == itemPath; }, backlog, &history))
        return true;
    std::cerr << "    expected change type " << static_cast<int>(type) << ": " << toPrintable(itemPath) << "; " << history.size() << " other changes" << '\n';
    history.resize(std::min<size_t>(history.size(), 20));
    dumpChanges(history);
    return false;
}


//a letter without a drive; none left is a failure of the test, not a reason to skip it
std::optional<char> getFreeDriveLetter()
{
    for (char letter = 'P'; letter <= 'Y'; ++letter)
        if (::GetDriveTypeW((std::wstring(1, letter) + L":\\").c_str()) == DRIVE_NO_ROOT_DIR)
            return letter;
    reportFailure(__FILE__, __LINE__, "no free drive letter from P: to Y:");
    return std::nullopt;
}
}


TEST_CASE(windowsDirWatcher)
{
    using ChangeType = DirWatcher::ChangeType;

    if (wineLacks("directory watching below the watched folder, and of the folder itself (ReadDirectoryChangesW())"))
        return;

    //paths longer than MAX_PATH, Unicode names; writing a file is no "update" of its folder
    {
        const Zstring watchedPath = appendPath(appendPath(testDir, Zstring(120, 'a')), Zstring(120, 'b'));
        const Zstring subPath = appendPath(watchedPath, "\xE6\x97\xA5\xE6\x9C\xAC " + Zstring(120, 'c'));
        createDirectoryIfMissingRecursion(subPath);
        DirWatcher watcher(watchedPath); //throw FileError

        const Zstring filePath = appendPath(subPath, "d\xC3\xA9j\xC3\xA0 vu \xF0\x9F\x98\x80.txt");
        writeFile(filePath, "x");
        std::vector<DirWatcher::Change> backlog;
        std::vector<DirWatcher::Change> history;
        CHECK(waitForChange(watcher, [&](const DirWatcher::Change& c) { return c.type == ChangeType::create && c.itemPath == filePath; }, backlog, &history));
        removeFilePlain(filePath);
        CHECK(waitForChange(watcher, [&](const DirWatcher::Change& c) { return c.type == ChangeType::remove && c.itemPath == filePath; }, backlog, &history));
        CHECK(std::none_of(history.begin(), history.end(), [&](const DirWatcher::Change& c) { return c.itemPath == subPath; }));
        CHECK(watcher.fetchChanges([] {}, std::chrono::milliseconds(50)).empty());
    }

    //a junction as watched folder: paths are reported as passed to DirWatcher
    {
        const Zstring targetPath = appendPath(testDir, "junction target");
        createDirectory(targetPath);
        const Zstring junction = appendPath(testDir, "watched junction");
        const auto [exitCode, output] = runCmd("mklink /J " + escapeCommandArg(junction) + ' ' + escapeCommandArg(targetPath)); //throw SysError
        CHECK_EQUAL(exitCode, 0);
        DirWatcher watcher(junction); //throw FileError
        writeFile(appendPath(targetPath, "file.txt"), "x");
        CHECK(changeArrives(watcher, ChangeType::create, appendPath(junction, "file.txt")));
        CHECK_NO_THROW(removeSymlinkPlain(junction)); //std::filesystem::remove_all() overlooks a junction whose target is gone
    }

    //changes made through short (8.3) names: reported with the long ones
    {
        const Zstring watchedPath = appendPath(testDir, "watched 8.3");
        const Zstring subPath = appendPath(watchedPath, "folder with long name");
        createDirectoryIfMissingRecursion(subPath);
        std::wstring shortPath(1000, L'\0');
        shortPath.resize(::GetShortPathNameW(toWinApiPath(subPath).c_str(), shortPath.data(), static_cast<DWORD>(shortPath.size())));
        if (shortPath.empty() || !contains(afterLast(shortPath, L'\\', IfNotFoundReturn::all), L'~'))
            std::cout << "   no short (8.3) names on this volume" << std::endl;
        else
        {
            DirWatcher watcher(watchedPath); //throw FileError
            const Zstring subPathShort = appendPath(watchedPath, getItemName(utfTo<Zstring>(shortPath)));
            writeFile(appendPath(subPathShort, "another long file name.txt"), "x");
            CHECK(changeArrives(watcher, ChangeType::create, appendPath(subPath, "another long file name.txt")));
        }
    }

    //more changes than fit into the buffers: reported as change of the watched folder, and the watch goes on
    {
        const Zstring watchedPath = appendPath(testDir, "watched overflow");
        createDirectory(watchedPath);
        DirWatcher watcher(watchedPath); //throw FileError
        for (int i = 0; i < 3000; ++i)
            writeFile(appendPath(watchedPath, Zstring(200, 'x') + numberTo<Zstring>(i)), "");
        CHECK(changeArrives(watcher, ChangeType::update, watchedPath));
        writeFile(appendPath(watchedPath, "after.txt"), "x");
        CHECK(changeArrives(watcher, ChangeType::create, appendPath(watchedPath, "after.txt")));
    }

    //the watched folder is renamed: Windows doesn't notify, the folder handle follows it. Reported again and again: the watch is over
    {
        const Zstring watchedPath = appendPath(testDir, "watched to rename");
        createDirectory(watchedPath);
        DirWatcher watcher(watchedPath); //throw FileError
        const Zstring renamedPath = appendPath(testDir, "renamed");
        CHECK_NO_THROW(moveAndRenameItem(watchedPath, renamedPath, false)); //not blocked by the watch
        CHECK(changeArrives(watcher, ChangeType::baseFolderUnavailable, watchedPath));
        CHECK(changeArrives(watcher, ChangeType::baseFolderUnavailable, watchedPath));
    }

    //...and another folder takes its place: changes there would never be seen => also "unavailable"
    {
        const Zstring watchedPath = appendPath(testDir, "watched to replace");
        createDirectory(watchedPath);
        DirWatcher watcher(watchedPath); //throw FileError
        moveAndRenameItem(watchedPath, appendPath(testDir, "replaced"), false);
        createDirectory(watchedPath);
        CHECK(changeArrives(watcher, ChangeType::baseFolderUnavailable, watchedPath));
    }

    //the watched folder's parent is renamed
    {
        const Zstring watchedPath = appendPath(appendPath(testDir, "parent"), "watched");
        createDirectoryIfMissingRecursion(watchedPath);
        std::optional<DirWatcher> watcher;
        watcher.emplace(watchedPath); //throw FileError
        std::error_code ec;
        fs::rename(toPath(appendPath(testDir, "parent")), toPath(appendPath(testDir, "parent renamed")), ec);
        if (ec) //Windows refuses while something below is open
        {
            std::cout << "   parent of a watched folder can't be renamed: " << ec.message() << std::endl;
            CHECK(watcher->fetchChanges([] {}, std::chrono::milliseconds(50)).empty());
            watcher.reset(); //the watch is what blocks it, and only as long as it exists
            CHECK_NO_THROW(fs::rename(toPath(appendPath(testDir, "parent")), toPath(appendPath(testDir, "parent renamed"))));
        }
        else
            CHECK(changeArrives(*watcher, ChangeType::baseFolderUnavailable, watchedPath));
    }

    //the watched folder is removed: its name is free as soon as this is reported
    {
        const Zstring watchedPath = appendPath(testDir, "watched to remove");
        createDirectory(watchedPath);
        DirWatcher watcher(watchedPath); //throw FileError
        CHECK_NO_THROW(removeDirectoryPlainRecursion(watchedPath));
        CHECK(changeArrives(watcher, ChangeType::baseFolderUnavailable, watchedPath));
        CHECK_NO_THROW(createDirectory(watchedPath));
        CHECK_NO_THROW(DirWatcher{watchedPath});
    }

    //Windows cancels reads when the thread that started them ends: the watch must go on
    {
        const Zstring watchedPath = appendPath(testDir, "watched from thread");
        createDirectory(watchedPath);
        std::unique_ptr<DirWatcher> watcher;
        std::thread([&] { watcher = std::make_unique<DirWatcher>(watchedPath); }).join();
        (void)watcher->fetchChanges([] {}, std::chrono::milliseconds(50)); //throw FileError; may be an "update" of the folder
        writeFile(appendPath(watchedPath, "file.txt"), "x");
        CHECK(changeArrives(*watcher, ChangeType::create, appendPath(watchedPath, "file.txt")));
    }

    //the drive of the watched folder disappears (a drive letter for a folder: no admin rights needed)
    if (const std::optional<char> letter = getFreeDriveLetter())
    {
        const Zstring watchedPath = appendPath(testDir, "watched drive");
        createDirectory(watchedPath);
        const Zstring drive = Zstring(1, *letter) + ':';
        const auto [exitCode, output] = runCmd("subst " + drive + ' ' + escapeCommandArg(watchedPath)); //throw SysError
        CHECK_EQUAL(exitCode, 0);
        bool attached = exitCode == 0;
        ZEN_ON_SCOPE_EXIT(if (attached) try { (void)runCmd("subst " + drive + " /D"); } catch (const SysError&) {});

        DirWatcher watcher(drive + "\\"); //throw FileError
        writeFile(appendPath(watchedPath, "file.txt"), "x");
        CHECK(changeArrives(watcher, ChangeType::create, drive + "\\file.txt"));

        CHECK_EQUAL(runCmd("subst " + drive + " /D").first, 0);
        attached = false;
        CHECK(changeArrives(watcher, ChangeType::baseFolderUnavailable, drive + "\\"));
    }
}


namespace
{
void deleteFromTrash(const Zstring& trashPath) //throw FileError; only what the test put there
{
    if (getItemType(trashPath) == ItemType::file)
        removeFilePlain(trashPath); //throw FileError
    else
        removeDirectoryPlainRecursion(trashPath); //throw FileError; junctions: not followed
    removeTrashInfo(trashPath);
}


std::string getApartment() //of the current thread
{
    APTTYPE type = {};
    APTTYPEQUALIFIER qualifier = {};
    if (const HRESULT hr = ::CoGetApartmentType(&type, &qualifier);
        FAILED(hr))
        return hr == CO_E_NOTINITIALIZED ? "none" : "error";
    if (type == APTTYPE_MTA)
        return qualifier == APTTYPEQUALIFIER_IMPLICIT_MTA ? "none (implicit MTA)" : "MTA"; //implicit: another thread is in the MTA
    return type == APTTYPE_STA || type == APTTYPE_MAINSTA ? "STA" : "other";
}


}


SANDBOX_TEST_CASE(windowsRecycler)
{
    if (wineLacks("the recycle bin (IFileOperation)"))
        return;

    const Zstring prefix = "zen_test " + numberTo<Zstring>(::GetTickCount64()) + ' ';

    //names and paths that mean something else for the shell, or that it can't handle: an error, and nothing is deleted. Not
    //RecycleBinUnavailable: FreeFileSync deletes permanently then
    const Zstring plainPath = appendPath(testDir, prefix + "name");
    writeFile(plainPath, "plain");
    for (const Zstring& itemPath :
         {
             plainPath + '.', plainPath + ' ',
             appendPath(appendPath(appendPath(testDir, Zstring(120, 'a')), Zstring(120, 'b')), "long.txt"),
         })
    {
        createDirectoryIfMissingRecursion(*getParentFolderPath(itemPath));
        writeFile(itemPath, "keep");
        CHECK_THROWS_NOT(FileError, RecycleBinUnavailable, moveToRecycleBin(itemPath));
        CHECK_EQUAL(readFile(itemPath), std::string("keep"));
    }
    CHECK_EQUAL(readFile(plainPath), std::string("plain"));

    //device names: ordinary names for newer Windows versions (with extension, or at all). Either is fine, but nothing in between
    for (const char* name : {"NUL.txt", "NUL", "COM1"})
    {
        const Zstring itemPath = appendPath(testDir, name);
        writeFile(itemPath, name);
        try
        {
            const Zstring trashPath = impl::moveToRecycleBinGetTrashPath(itemPath); //throw FileError, RecycleBinUnavailable
            CHECK(!pathExists(itemPath));
            CHECK_EQUAL(readFile(trashPath), std::string(name));
            deleteFromTrash(trashPath); //throw FileError
        }
        catch (const FileError&) { CHECK_EQUAL(readFile(itemPath), std::string(name)); }
    }

    //read-only and hidden: recycled without asking
    CHECK_NO_THROW(setAttribs(plainPath, "+r +h"));
    CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(plainPath)));
    CHECK(!pathExists(plainPath));

    //a file in use: an error, the file stays
    {
        writeFile(plainPath, "in use");
        std::ifstream holdOpen(toPath(plainPath), std::ios::binary);
        CHECK(holdOpen.is_open());
        try
        {
            moveToRecycleBin(plainPath); //throw FileError, RecycleBinUnavailable
            CHECK(false);
        }
        catch (const RecycleBinUnavailable& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }
        catch (const FileError& e)
        {
            std::cout << "   file in use: " << utfTo<std::string>(replaceCpy(e.toString(), L"\n\n", L" ")) << std::endl;
            CHECK(contains(e.toString(), L"ERROR_SHARING_VIOLATION"));
        }
        CHECK(pathExists(plainPath));
    }
    CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(plainPath))); //closed: works

    //a junction: the junction only
    const Zstring targetPath = appendPath(testDir, "junction target");
    createDirectory(targetPath);
    writeFile(appendPath(targetPath, "keep.txt"), "keep");
    const Zstring junction = appendPath(testDir, prefix + "junction");
    CHECK_EQUAL(runCmd("mklink /J " + escapeCommandArg(junction) + ' ' + escapeCommandArg(targetPath)).first, 0);
    CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(junction)));
    CHECK(!pathExists(junction));
    CHECK_EQUAL(readFile(appendPath(targetPath, "keep.txt")), std::string("keep"));

    //symbolic links: the link only
    for (const bool folderLink : {false, true})
    {
        const Zstring linkPath = appendPath(testDir, prefix + (folderLink ? "folder link" : "file link"));
        if (folderLink)
            fs::create_directory_symlink(toPath(targetPath), toPath(linkPath));
        else
            fs::create_symlink(toPath(appendPath(targetPath, "keep.txt")), toPath(linkPath));

        Zstring trashPath;
        CHECK_NO_THROW(trashPath = impl::moveToRecycleBinGetTrashPath(linkPath));
        CHECK(!pathExists(linkPath));
        CHECK(!trashPath.empty() && fs::is_symlink(fs::symlink_status(toPath(trashPath)))); //the link itself is in the recycle bin
        if (!trashPath.empty())
        {
            fs::remove(toPath(trashPath)); //std::filesystem: doesn't follow links
            removeTrashInfo(trashPath);
        }
        CHECK_EQUAL(readFile(appendPath(targetPath, "keep.txt")), std::string("keep"));
    }

    //a folder with an item in use: nothing is recycled or deleted, not even the other items
    {
        const Zstring folderPath = appendPath(testDir, prefix + "folder in use");
        createDirectory(folderPath);
        for (const char* name : {"a", "in use", "z"})
            writeFile(appendPath(folderPath, name), name);
        {
            std::ifstream holdOpen(toPath(appendPath(folderPath, "in use")), std::ios::binary);
            CHECK(holdOpen.is_open());
            CHECK_THROWS_NOT(FileError, RecycleBinUnavailable, moveToRecycleBin(folderPath));
        }
        for (const char* name : {"a", "in use", "z"})
            CHECK_EQUAL(readFile(appendPath(folderPath, name)), std::string(name));
        CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(folderPath)));
    }

    //a folder with a short path, but long ones below: recycled with everything in it, or not at all
    for (const bool checkSize : {true, false})
    {
        const Zstring folderPath = appendPath(testDir, prefix + "deep folder");
        const Zstring relPath = appendPath(appendPath(Zstring(120, 'a'), Zstring(120, 'b')), "file.txt");
        createDirectoryIfMissingRecursion(*getParentFolderPath(appendPath(folderPath, relPath)));
        writeFile(appendPath(folderPath, relPath), "deep");
        try
        {
            const Zstring trashPath = checkSize ? impl::moveToRecycleBinGetTrashPath(folderPath) : impl::moveToRecycleBinTest(folderPath, {.checkSize = false}); //throw FileError, RecycleBinUnavailable
            CHECK(!pathExists(folderPath));
            CHECK_EQUAL(readFile(appendPath(trashPath, relPath)), std::string("deep"));
            deleteFromTrash(trashPath); //throw FileError
            std::cout << "   folder with paths of 260+ characters: recycled" << std::endl;
        }
        catch (const RecycleBinUnavailable& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }
        catch (const FileError& e)
        {
            std::cout << "   folder with paths of 260+ characters: " << utfTo<std::string>(replaceCpy(e.toString(), L"\n\n", L" ")) << std::endl;
            CHECK_EQUAL(readFile(appendPath(folderPath, relPath)), std::string("deep"));
            removeDirectoryPlainRecursion(folderPath);
        }
    }

    //Explorer takes the folder of a saved web page along
    const Zstring pagePath = appendPath(testDir, prefix + "page.html");
    const Zstring pageFilesPath = appendPath(testDir, prefix + "page_files");
    writeFile(pagePath, "x");
    createDirectory(pageFilesPath);
    CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(pagePath)));
    CHECK(!pathExists(pagePath));
    CHECK(pathExists(pageFilesPath));

    //the calling thread's COM apartment: works in each, and doesn't change
    CHECK(startsWith(getApartment(), "none"));
    for (const auto& [name, coInit] :
         {
             std::pair<std::string, std::optional<DWORD>>{"none", std::nullopt},
             std::pair<std::string, std::optional<DWORD>>{"STA", COINIT_APARTMENTTHREADED},
             std::pair<std::string, std::optional<DWORD>>{"MTA", COINIT_MULTITHREADED},
         })
        std::thread([&]
        {
            if (coInit)
                CHECK(SUCCEEDED(::CoInitializeEx(nullptr, *coInit)));
            const Zstring itemPath = appendPath(testDir, prefix + "from " + utfTo<Zstring>(name));
            writeFile(itemPath, "x");
            CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(itemPath)));
            CHECK(!pathExists(itemPath));
            CHECK(startsWith(getApartment(), name));
            if (coInit)
                ::CoUninitialize();
        }).join();
    CHECK(startsWith(getApartment(), "none"));

    //several threads at a time, like FreeFileSync's parallel file operations
    {
        std::vector<std::vector<Zstring>> trashPaths(4);
        std::vector<std::string> errors(4);
        std::vector<std::thread> workers;
        for (size_t t = 0; t < trashPaths.size(); ++t)
            workers.emplace_back([&, t]
        {
            try
            {
                for (int i = 0; i < 5; ++i)
                {
                    const Zstring itemPath = appendPath(testDir, prefix + "thread " + numberTo<Zstring>(t) + ' ' + numberTo<Zstring>(i));
                    writeFile(itemPath, "x");
                    trashPaths[t].push_back(impl::moveToRecycleBinGetTrashPath(itemPath)); //throw FileError, RecycleBinUnavailable
                }
            }
            catch (...) { errors[t] = describeCurrentException(); }
        });
        for (std::thread& worker : workers)
            worker.join();
        for (size_t t = 0; t < trashPaths.size(); ++t)
        {
            CHECK_EQUAL(errors[t], std::string());
            CHECK_EQUAL(trashPaths[t].size(), static_cast<size_t>(5));
            for (const Zstring& trashPath : trashPaths[t])
                CHECK_NO_THROW(deleteFromTrash(trashPath));
        }
    }

    //no recycle bin: network shares. The administrators' share of the own computer, where it is accessible
    const Zstring sharePath = "\\\\localhost\\" + Zstring(1, testDir[0]) + '$' + Zstring(testDir.begin() + 2, testDir.end());
    if (!pathExists(sharePath))
        std::cout << "   no access to " << toPrintable(sharePath) << ": test without network share" << std::endl;
    else
    {
        const Zstring itemPath = appendPath(sharePath, "on share.txt");
        writeFile(itemPath, "keep");
        CHECK_THROWS(RecycleBinUnavailable, moveToRecycleBin(itemPath));
        CHECK_EQUAL(readFile(itemPath), std::string("keep"));
    }
}


namespace
{
//"MaxCapacity" and "NukeOnDelete" of the recycle bin (HKEY_CURRENT_USER)
std::optional<DWORD> getRecyclerSetting(const std::wstring& key, const wchar_t* name)
{
    DWORD value = 0;
    DWORD size = sizeof(value);
    if (::RegGetValueW(HKEY_CURRENT_USER, key.c_str(), name, RRF_RT_REG_DWORD, nullptr, &value, &size) != ERROR_SUCCESS)
        return std::nullopt;
    return value;
}

void setRecyclerSetting(const std::wstring& key, const wchar_t* name, DWORD value)
{
    CHECK_EQUAL(::RegSetKeyValueW(HKEY_CURRENT_USER, key.c_str(), name, REG_DWORD, &value, sizeof(value)), static_cast<LSTATUS>(ERROR_SUCCESS));
}

const wchar_t bitBucketKey[] = LR"(Software\Microsoft\Windows\CurrentVersion\Explorer\BitBucket\)";
const wchar_t policyKey   [] = LR"(Software\Microsoft\Windows\CurrentVersion\Policies\Explorer)";


//sets registry values of the user, and restores what was there before
class RegistryGuard
{
public:
    RegistryGuard(const std::wstring& key, const std::vector<std::wstring>& names) : key_(key)
    {
        HKEY hKey = nullptr;
        keyExisted_ = ::RegOpenKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, KEY_READ, &hKey) == ERROR_SUCCESS;
        if (keyExisted_)
            ::RegCloseKey(hKey);
        for (const std::wstring& name : names)
            before_.emplace_back(name, getRecyclerSetting(key, name.c_str()));
    }

    ~RegistryGuard()
    {
        if (!keyExisted_)
            ::RegDeleteKeyW(HKEY_CURRENT_USER, key_.c_str());
        else
            for (const auto& [name, value] : before_)
                if (value)
                    ::RegSetKeyValueW(HKEY_CURRENT_USER, key_.c_str(), name.c_str(), REG_DWORD, &*value, sizeof(*value));
                else
                    ::RegDeleteKeyValueW(HKEY_CURRENT_USER, key_.c_str(), name.c_str());
    }

    void set(const wchar_t* name, DWORD value) const { setRecyclerSetting(key_, name, value); }

private:
    RegistryGuard           (const RegistryGuard&) = delete;
    RegistryGuard& operator=(const RegistryGuard&) = delete;

    const std::wstring key_;
    bool keyExisted_ = false;
    std::vector<std::pair<std::wstring, std::optional<DWORD>>> before_;
};


//a user folder (Music, Pictures...) redirected for a moment
class RedirectedFolder
{
public:
    RedirectedFolder(const std::wstring& folderGuid, const Zstring& folderPath) : settings_(bitBucketKey + (LR"(KnownFolder\)" + folderGuid), {L"MaxCapacity", L"NukeOnDelete"})
    {
        CHECK(SUCCEEDED(::CLSIDFromString(folderGuid.c_str(), &folderId_)));
        CHECK(SUCCEEDED(::SHGetKnownFolderPath(folderId_, KF_FLAG_DONT_VERIFY, nullptr, &pathBefore_)) && pathBefore_);
        if (pathBefore_)
            CHECK(SUCCEEDED(::SHSetKnownFolderPath(folderId_, 0, nullptr, utfTo<std::wstring>(folderPath).c_str())));
    }

    ~RedirectedFolder()
    {
        if (pathBefore_)
            CHECK(SUCCEEDED(::SHSetKnownFolderPath(folderId_, 0, nullptr, pathBefore_)));
        ::CoTaskMemFree(pathBefore_);
    }

    const RegistryGuard& getSettings() const { return settings_; } //of the recycle bin

private:
    RedirectedFolder           (const RedirectedFolder&) = delete;
    RedirectedFolder& operator=(const RedirectedFolder&) = delete;

    const RegistryGuard settings_;
    GUID folderId_ = {};
    PWSTR pathBefore_ = nullptr;
};


//file with the given size that needs no space on disk; the recycle bin counts the full size
void writeSparseFile(const Zstring& filePath, uint64_t fileSize) //throw SysError
{
    writeFile(filePath, "");
    CHECK_EQUAL(runCmd("fsutil sparse setflag " + escapeCommandArg(filePath)).first, 0);
    CHECK_EQUAL(runCmd("fsutil file seteof " + escapeCommandArg(filePath) + ' ' + numberTo<Zstring>(fileSize)).first, 0);
}


//virtual hard disk with one volume
class TestVolume
{
public:
    TestVolume(const Zstring& folderPath, int megaBytes, const std::string& fileSystem, const std::string& label = "ZENTEST") : //throw SysError
        folderPath_(folderPath), imagePath_(appendPath(folderPath, "volume " + numberTo<Zstring>(megaBytes) + ".vhdx")), selectDisk_("select vdisk file=\"" + utfTo<std::string>(appendPath(folderPath, "volume " + numberTo<Zstring>(megaBytes) + ".vhdx")) + "\"\n")
    {
        const std::optional<char> letter = getFreeDriveLetter();
        if (!letter)
            throw SysError(L"no free drive letter");
        drive_ = Zstring(1, *letter) + ":\\";

        const std::string imagePath = utfTo<std::string>(appendPath(folderPath, "volume " + numberTo<Zstring>(megaBytes) + ".vhdx"));
        ZEN_ON_SCOPE_FAIL(try { runDiskpart(selectDisk_ + "detach vdisk\n"); } catch (const SysError&) {}); //no destructor call: may be attached already
        runDiskpart("create vdisk file=\"" + imagePath + "\" maximum=" + std::to_string(megaBytes) + " type=expandable\n" + selectDisk_ + "attach vdisk\n"
                    "create partition primary\nformat fs=" + fileSystem + " quick label=\"" + label + "\"\nassign letter=" + *letter + '\n'); //throw SysError
        attached_ = true;

        std::wstring volumeName(100, L'\0');
        CHECK(::GetVolumeNameForVolumeMountPointW(utfTo<std::wstring>(drive_).c_str(), volumeName.data(), static_cast<DWORD>(volumeName.size())));
        const std::wstring volumeGuid = afterFirst<std::wstring>(beforeFirst<std::wstring>(volumeName, L'}', IfNotFoundReturn::none), L'{', IfNotFoundReturn::none);
        CHECK(!volumeGuid.empty());
        settingsKey_ = bitBucketKey + (LR"(Volume\{)" + volumeGuid + L'}');
        std::cout << "   volume of " << megaBytes << " MB attached as " << utfTo<std::string>(drive_) << std::endl;
    }

    ~TestVolume()
    {
        ::RegDeleteKeyW(HKEY_CURRENT_USER, settingsKey_.c_str());
        try { detach(); /*throw SysError*/ }
        catch (const SysError& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }
    }

    void detach() //throw SysError
    {
        if (attached_)
            runDiskpart(selectDisk_ + "detach vdisk\n"); //throw SysError
        attached_ = false;
    }

    void detachRemoved() //throw SysError; after safelyRemove(): there is no disk anymore that diskpart could detach
    {
        const std::wstring imagePath = utfTo<std::wstring>(imagePath_);
        VIRTUAL_STORAGE_TYPE type = {.DeviceId = VIRTUAL_STORAGE_TYPE_DEVICE_VHDX,
                                     .VendorId = {0xec984aec, 0xa0f9, 0x47e9, {0x90, 0x1f, 0x71, 0x41, 0x5a, 0x66, 0x34, 0x5b}}}; //VIRTUAL_STORAGE_TYPE_VENDOR_MICROSOFT
        HANDLE hDisk = nullptr;
        if (const DWORD ec = ::OpenVirtualDisk(&type, imagePath.c_str(), VIRTUAL_DISK_ACCESS_DETACH, OPEN_VIRTUAL_DISK_FLAG_NONE, nullptr, &hDisk);
            ec != ERROR_SUCCESS)
            throw SysError(formatSystemError("OpenVirtualDisk", ec));
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hDisk));

        if (const DWORD ec = ::DetachVirtualDisk(hDisk, DETACH_VIRTUAL_DISK_FLAG_NONE, 0);
            ec != ERROR_SUCCESS)
            throw SysError(formatSystemError("DetachVirtualDisk", ec));
        attached_ = false;
    }

    const Zstring& getDrive() const { return drive_; }
    const std::wstring& getSettingsKey() const { return settingsKey_; } //of the recycle bin

private:
    void runDiskpart(const std::string& commands) const //throw SysError
    {
        const Zstring scriptPath = appendPath(folderPath_, "diskpart.txt");
        writeFile(scriptPath, commands);
        const auto [exitCode, output] = consoleExecute("diskpart /s " + escapeCommandArg(scriptPath), 120'000); //throw SysError, SysErrorTimeOut
        if (exitCode != 0)
            throw SysError(L"diskpart: exit code " + numberTo<std::wstring>(exitCode) + L'\n' + utfTo<std::wstring>(output));
    }

    const Zstring folderPath_;
    const Zstring imagePath_;
    const std::string selectDisk_;
    Zstring drive_;
    std::wstring settingsKey_;
    bool attached_ = false;
};


//the item must still be there, and the error must not be RecycleBinUnavailable, for which FreeFileSync deletes permanently
void checkNotRecycled(const Zstring& itemPath, const impl::RecycleTestOptions& testOptions)
{
    try
    {
        (void)impl::moveToRecycleBinTest(itemPath, testOptions); //throw FileError, RecycleBinUnavailable, ErrorDeletedPermanently
        reportFailure(__FILE__, __LINE__, "not refused: " + toPrintable(itemPath));
    }
    catch (const RecycleBinUnavailable&   e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }
    catch (const ErrorDeletedPermanently& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }
    catch (const FileError& e) { std::cout << "   " << utfTo<std::string>(replaceCpy(e.toString(), L"\n\n", L" ")) << std::endl; }
    CHECK(pathExists(itemPath));
}
}


//not a test of its own: moves one item to the recycle bin, for recycleInNewProcess()
TEST_CASE(windowsRecyclerChild)
{
    std::wstring itemPath(32768, L'\0');
    itemPath.resize(::GetEnvironmentVariableW(L"ZEN_TEST_RECYCLE_ITEM", itemPath.data(), static_cast<DWORD>(itemPath.size())));
    if (itemPath.empty())
        return;
    try
    {
        moveToRecycleBin(utfTo<Zstring>(itemPath)); //throw FileError, RecycleBinUnavailable
        std::cout << "RESULT recycled" << std::endl;
    }
    catch (const RecycleBinUnavailable&) { std::cout << "RESULT unavailable" << std::endl; }
    catch (const FileError& e) { std::cout << "RESULT " << utfTo<std::string>(replaceCpy(e.toString(), L'\n', L' ')) << std::endl; }
}


namespace
{
//the shell reads policies only once per process
std::string recycleInNewProcess(const Zstring& itemPath, const Zstring& tempFolderPath) //throw FileError, SysError
{
    ::SetEnvironmentVariableW(L"ZEN_TEST_RECYCLE_ITEM", utfTo<std::wstring>(itemPath).c_str());
    ZEN_ON_SCOPE_EXIT(::SetEnvironmentVariableW(L"ZEN_TEST_RECYCLE_ITEM", nullptr));
    const auto [exitCode, output] = runCmd(escapeCommandArg(getProcessPath()) + " --root " + escapeCommandArg(tempFolderPath) + " windowsRecyclerChild"); //throw FileError, SysError
    return utfTo<std::string>(trimCpy(beforeFirst(afterFirst(output, "RESULT ", IfNotFoundReturn::none), '\n', IfNotFoundReturn::all)));
}
}


//Recycle bin and directory watcher on volumes of their own (virtual hard disks), and redirected user folders. For a throwaway machine, i.e.
//GitHub's Windows runner, and only where the environment asks for it: needs admin rights, attaches disks, and changes the user's
//policies, the settings of the recycle bin and the places of Music and Pictures. All is restored, unless the test is killed
SANDBOX_TEST_CASE(windowsVolume)
{
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: attaches a virtual hard disk (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    const uint64_t megaByte = 1024 * 1024;
    {
        TestVolume volume(testDir, 100, "ntfs"); //throw SysError
        const Zstring drive = volume.getDrive();
        const std::wstring& settingsKey = volume.getSettingsKey();
        const Zstring filePath   = drive + "file";
        const Zstring folderPath = drive + "folder";

        auto writeItem = [&](bool inFolder, uint64_t fileSize)
        {
            if (inFolder)
                createDirectory(folderPath);
            writeFile(inFolder ? appendPath(folderPath, "sub file") : filePath, std::string(static_cast<size_t>(fileSize), 'x'));
            return inFolder ? folderPath : filePath;
        };
        auto removeItem = [&](const Zstring& itemPath) { std::error_code ec; fs::remove_all(toPath(itemPath), ec); };

        //items larger than the recycle bin's limit: with and without the check of the size, which is the same for the shell to the byte
        auto checkLimit = [&](uint64_t sizeLimit)
        {
            for (const bool inFolder : {false, true})
            {
                const Zstring tooLarge = writeItem(inFolder, sizeLimit + 1);
                checkNotRecycled(tooLarge, {});
                checkNotRecycled(tooLarge, {.checkSize = false});
                removeItem(tooLarge);
            }
        };
        //first use of the recycle bin on this volume: no settings yet => calculated like the shell will do
        CHECK(!getRecyclerSetting(settingsKey, L"MaxCapacity"));
        checkLimit(9 * megaByte);
        for (const bool inFolder : {false, true})
            CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(writeItem(inFolder, 9 * megaByte))));
        CHECK(getRecyclerSetting(settingsKey, L"MaxCapacity") == static_cast<DWORD>(9)); //10% of the volume

        setRecyclerSetting(settingsKey, L"MaxCapacity", 2); //changed by the user
        checkLimit(2 * megaByte);
        CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(writeItem(false, 2 * megaByte))));

        //the policy "Maximum allowed Recycle Bin size" [percent] is ignored by the shell => must not make us refuse, either
        {
            const RegistryGuard policy(policyKey, {L"RecycleBinSize"});
            policy.set(L"RecycleBinSize", 1); //1 MB
            CHECK_EQUAL(recycleInNewProcess(writeItem(false, 2 * megaByte), testDir), std::string("recycled")); //(goes away with the volume)

            ::RegDeleteKeyW(HKEY_CURRENT_USER, settingsKey.c_str()); //...also for new settings?
            CHECK_EQUAL(recycleInNewProcess(writeItem(false, 2 * megaByte), testDir), std::string("recycled"));
            CHECK(getRecyclerSetting(settingsKey, L"MaxCapacity") == static_cast<DWORD>(9));
        }

        //no recycle bin: the shell tells, whatever the size of the item
        auto checkUnavailable = [&](const char* what)
        {
            for (const uint64_t fileSize : {0, 1, 20 * 1024 * 1024})
            {
                const Zstring itemPath = writeItem(false, fileSize);
                CHECK_THROWS(RecycleBinUnavailable, moveToRecycleBin(itemPath));
                CHECK(pathExists(itemPath));
                removeItem(itemPath);
            }
            std::cout << "   " << what << ": RecycleBinUnavailable" << std::endl;
        };
        {
            const RegistryGuard policy(policyKey, {L"NoRecycleFiles"});
            policy.set(L"NoRecycleFiles", 1);
            for (const uint64_t fileSize : {0, 1, 20 * 1024 * 1024})
            {
                const Zstring itemPath = writeItem(false, fileSize);
                CHECK_EQUAL(recycleInNewProcess(itemPath, testDir), std::string("unavailable"));
                CHECK(pathExists(itemPath));
                removeItem(itemPath);
            }
        }
        setRecyclerSetting(settingsKey, L"NukeOnDelete", 1);
        checkUnavailable("recycle bin turned off");
        setRecyclerSetting(settingsKey, L"NukeOnDelete", 0);
        setRecyclerSetting(settingsKey, L"MaxCapacity", 0);
        checkUnavailable("size limit 0");
        setRecyclerSetting(settingsKey, L"MaxCapacity", 9);

        //data is lost after all, or may be: must be reported with the exception, and in the extra log, which gets into the sync log as error even
        //if FreeFileSync tries again or the sync is cancelled
        (void)fetchExtraLog();
        auto checkLossLogged = [&](const char* message)
        {
            const ErrorLog log = fetchExtraLog();
            CHECK_EQUAL(log.size(), static_cast<size_t>(1));
            CHECK(!log.empty() && log[0].type == MSG_TYPE_ERROR && contains(log[0].message, message));
        };
        //- the shell deletes permanently (here because it is allowed to)
        const impl::RecycleTestOptions destroy{.checkSize = false, .allowDestruction = true};
        (void)writeItem(false, 20 * megaByte);
        CHECK_THROWS(ErrorDeletedPermanently, impl::moveToRecycleBinTest(filePath, destroy));
        CHECK(!pathExists(filePath));
        checkLossLogged("it was deleted permanently");
        CHECK_THROWS_NOT(FileError, ErrorDeletedPermanently, moveToRecycleBin(filePath)); //just missing, no new loss
        CHECK(fetchExtraLog().empty());

        //- ...and another program makes a new item with this name at once
        (void)writeItem(false, 20 * megaByte);
        CHECK_THROWS(ErrorDeletedPermanently, impl::moveToRecycleBinTest(filePath, {.checkSize = false, .allowDestruction = true, .onAfterShell = [&]
        {
            CHECK(!pathExists(filePath));
            writeFile(filePath, "new");
        }}));
        checkLossLogged("it was deleted permanently");
        CHECK_EQUAL(readFile(filePath), std::string("new"));
        CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(filePath)));

        //- it can't be found out if the item still exists: its deletion is pending, until the last handle is closed
        (void)writeItem(false, 20 * megaByte);
        {
            HANDLE hFile = INVALID_HANDLE_VALUE;
            ZEN_ON_SCOPE_EXIT(if (hFile != INVALID_HANDLE_VALUE) ::CloseHandle(hFile));
            CHECK_THROWS_NOT(FileError, ErrorDeletedPermanently, impl::moveToRecycleBinTest(filePath, {.checkSize = false, .onAfterShell = [&]
            {
                hFile = ::CreateFileW(toWinApiPath(filePath).c_str(), DELETE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
                FILE_DISPOSITION_INFO deleteFile = {.DeleteFile = TRUE}; //unlike DeleteFile(): the name stays until then
                CHECK(hFile != INVALID_HANDLE_VALUE && ::SetFileInformationByHandle(hFile, FileDispositionInfo, &deleteFile, sizeof(deleteFile)));
            }}));
        }
        checkLossLogged("It is not known");

        //- the shell was told to cancel, but the item is gone
        (void)writeItem(false, 20 * megaByte);
        CHECK_THROWS(ErrorDeletedPermanently, impl::moveToRecycleBinTest(filePath, {.onAfterShell = [&] { fs::remove(toPath(filePath)); }}));
        checkLossLogged("it was deleted permanently");

        //- parts of a folder are gone
        CHECK_THROWS_NOT(FileError, ErrorDeletedPermanently, impl::moveToRecycleBinTest(writeItem(true, 20 * megaByte), {.checkSize = false, .pretendPartsDeleted = true}));
        checkLossLogged("Parts of the folder");
        removeItem(folderPath);

        //no loss: nothing extra
        CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(writeItem(false, 1))));
        checkNotRecycled(writeItem(false, 20 * megaByte), {});
        removeItem(filePath);
        CHECK(fetchExtraLog().empty());

        //the volume goes away while a folder on it is watched
        const Zstring watchedPath = drive + "watched";
        createDirectory(watchedPath);
        DirWatcher watcher(watchedPath); //throw FileError
        writeFile(appendPath(watchedPath, "file.txt"), "x");
        CHECK(changeArrives(watcher, DirWatcher::ChangeType::create, appendPath(watchedPath, "file.txt")));
        CHECK_NO_THROW(volume.detach());
        CHECK(changeArrives(watcher, DirWatcher::ChangeType::baseFolderUnavailable, watchedPath));
    }

    //10% of the first 40 GB, 5% of the rest (the file is sparse, and the image grows as needed: a few MB on disk)
    {
        TestVolume volume(testDir, 60 * 1024, "ntfs"); //throw SysError
        const uint64_t sizeLimit = 5119 * megaByte;
        const Zstring filePath = volume.getDrive() + "sparse";
        CHECK(!getRecyclerSetting(volume.getSettingsKey(), L"MaxCapacity"));
        writeSparseFile(filePath, sizeLimit + 1);
        checkNotRecycled(filePath, {});
        checkNotRecycled(filePath, {.checkSize = false});
        writeSparseFile(filePath, sizeLimit);
        CHECK_NO_THROW(deleteFromTrash(impl::moveToRecycleBinGetTrashPath(filePath)));
        CHECK(getRecyclerSetting(volume.getSettingsKey(), L"MaxCapacity") == static_cast<DWORD>(5119));

        //the drive is removed before the result can be checked: "not found" doesn't mean that the item was deleted
        writeSparseFile(filePath, sizeLimit + 1);
        (void)fetchExtraLog();
        CHECK_THROWS_NOT(FileError, ErrorDeletedPermanently, impl::moveToRecycleBinTest(filePath, {.checkSize = false, .onAfterShell = [&] { volume.detach(); }}));
        CHECK(!pathExists(filePath));
        const ErrorLog log = fetchExtraLog();
        CHECK(log.size() == 1 && contains(log[0].message, "It is not known"));
    }

    //too small for a recycle bin
    {
        TestVolume volume(testDir, 8, "fat"); //throw SysError
        const Zstring filePath = volume.getDrive() + "file";
        writeFile(filePath, "x");
        CHECK_THROWS(RecycleBinUnavailable, moveToRecycleBin(filePath));
        CHECK(pathExists(filePath));

        //...and removed: nothing was deleted, the reason for that counts
        (void)fetchExtraLog();
        try
        {
            (void)impl::moveToRecycleBinTest(filePath, {.onAfterShell = [&] { volume.detach(); }});
            CHECK(false);
        }
        catch (const RecycleBinUnavailable& e) { CHECK(contains(e.toString(), L"It is not known if the item still exists")); }
        CHECK(!pathExists(filePath));
        CHECK(fetchExtraLog().empty());
    }

    //a user folder redirected to a network share: has a recycle bin, with settings of its own
    {
        const Zstring sharePath = "\\\\localhost\\" + Zstring(1, testDir[0]) + '$' + Zstring(testDir.begin() + 2, testDir.end());
        const Zstring redirectedPath = appendPath(sharePath, "redirected");
        createDirectory(redirectedPath);

        const RedirectedFolder outer(L"{33E28130-4E1E-4676-835A-98395C3BC3BB}" /*Pictures*/, redirectedPath);

        const Zstring filePath = appendPath(redirectedPath, "file");
        writeFile(filePath, std::string(3 * megaByte, 'x'));
        Zstring trashPath;
        CHECK_NO_THROW(trashPath = impl::moveToRecycleBinGetTrashPath(filePath)); //limit not known yet
        CHECK(contains(trashPath, "\\redirected\\$RECYCLE.BIN\\"));

        outer.getSettings().set(L"MaxCapacity", 1);
        writeFile(filePath, std::string(megaByte + 1, 'x'));
        checkNotRecycled(filePath, {});
        checkNotRecycled(filePath, {.checkSize = false});
        writeFile(filePath, std::string(megaByte, 'x'));
        CHECK_NO_THROW(trashPath = impl::moveToRecycleBinGetTrashPath(filePath));
        CHECK(!pathExists(filePath));

        //one redirected folder inside of another: the inner one's settings, in both directions
        {
            const Zstring innerPath = appendPath(redirectedPath, "inner");
            createDirectory(innerPath);
            const RedirectedFolder inner(L"{4BD8D571-6D19-48D3-BE97-422220080E43}" /*Music*/, innerPath); //comes last in the registry: don't take the first match
            const Zstring innerFilePath = appendPath(innerPath, "file");
            for (const auto& [limitOuter, limitInner] : {std::pair<DWORD, DWORD>{1, 5}, std::pair<DWORD, DWORD>{5, 1}})
            {
                outer.getSettings().set(L"MaxCapacity", limitOuter);
                inner.getSettings().set(L"MaxCapacity", limitInner);
                for (const bool checkSize : {true, false})
                {
                    writeFile(innerFilePath, std::string(3 * megaByte, 'x'));
                    if (limitInner == 1)
                        checkNotRecycled(innerFilePath, {.checkSize = checkSize});
                    else
                    {
                        CHECK_NO_THROW(trashPath = impl::moveToRecycleBinTest(innerFilePath, {.checkSize = checkSize}));
                        CHECK(contains(trashPath, "\\inner\\$RECYCLE.BIN\\"));
                    }
                }
            }
        }

        //beside of the redirected folder: no recycle bin
        const Zstring outsidePath = appendPath(sharePath, "outside");
        writeFile(outsidePath, "x");
        CHECK_THROWS(RecycleBinUnavailable, moveToRecycleBin(outsidePath));
        CHECK(pathExists(outsidePath));
        std::error_code ec; //including its recycle bin; the shell may still be busy with it
        for (int i = 0; i < 50; ++i)
            if (fs::remove_all(toPath(redirectedPath), ec); !ec)
                break;
            else
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
        CHECK(!ec);
    }
}


namespace
{
std::optional<DWORD> getDiskNumber(const std::wstring& devicePath)
{
    const HANDLE hDevice = ::CreateFileW(devicePath.c_str(), 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (hDevice == INVALID_HANDLE_VALUE)
        return {};
    ZEN_ON_SCOPE_EXIT(::CloseHandle(hDevice));

    STORAGE_DEVICE_NUMBER number = {};
    DWORD bytesReturned = 0;
    if (!::DeviceIoControl(hDevice, IOCTL_STORAGE_GET_DEVICE_NUMBER, nullptr, 0, &number, sizeof(number), &bytesReturned, nullptr))
        return {};
    return number.DeviceNumber;
}


//what "Safely Remove Hardware" does for the disk of a drive: ask all programs, then remove; returns who refused, empty if removed
std::wstring safelyRemove(const Zstring& drive) //"E:\"; throw SysError
{
    const std::optional<DWORD> diskNumber = getDiskNumber(L"\\\\.\\" + utfTo<std::wstring>(drive).substr(0, 2));
    if (!diskNumber)
        throw SysError(L"no disk number");

    GUID diskGuid = {0x53f56307, 0xb6bf, 0x11d0, {0x94, 0xf2, 0x00, 0xa0, 0xc9, 0x1e, 0xfb, 0x8b}}; //GUID_DEVINTERFACE_DISK
    ULONG length = 0;
    CHECK(::CM_Get_Device_Interface_List_SizeW(&length, &diskGuid, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS);
    std::wstring interfaces(length, L'\0');
    CHECK(::CM_Get_Device_Interface_ListW(&diskGuid, nullptr, interfaces.data(), length, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) == CR_SUCCESS);

    for (const wchar_t* path = interfaces.c_str(); *path; path += std::wstring(path).size() + 1)
        if (getDiskNumber(path) == diskNumber)
        {
            const DEVPROPKEY instanceIdKey = {{0x78c34fc8, 0x104a, 0x4aca, {0x9e, 0xa4, 0x52, 0x4d, 0x52, 0x99, 0x6e, 0x57}}, 256}; //DEVPKEY_Device_InstanceId
            DEVPROPTYPE type = 0;
            wchar_t instanceId[500] = {};
            ULONG size = sizeof(instanceId);
            CHECK(::CM_Get_Device_Interface_PropertyW(path, &instanceIdKey, &type, reinterpret_cast<BYTE*>(instanceId), &size, 0) == CR_SUCCESS);

            DEVINST device = 0;
            CHECK(::CM_Locate_DevNodeW(&device, instanceId, CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS);

            PNP_VETO_TYPE vetoType = PNP_VetoTypeUnknown;
            wchar_t vetoName[MAX_PATH] = {};
            const CONFIGRET rv = ::CM_Query_And_Remove_SubTreeW(device, &vetoType, vetoName, MAX_PATH, CM_REMOVE_NO_RESTART);
            return rv == CR_SUCCESS ? L"" : L"CONFIGRET " + numberTo<std::wstring>(rv) + L", veto type " + numberTo<std::wstring>(static_cast<int>(vetoType)) + L": " + vetoName;
        }
    throw SysError(L"disk not found");
}
}


SANDBOX_TEST_CASE(windowsSafelyRemove) //a USB drive with a folder that RealTimeSync watches
{
    if (wineLacks("virtual hard disks: \"safely remove\" of a drive"))
        return;
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: attaches a virtual hard disk (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    TestVolume volume(testDir, 42, "ntfs"); //throw SysError
    const Zstring folderPath = volume.getDrive() + "watched";
    createDirectory(folderPath); //throw FileError

    auto watcher = std::make_unique<DirWatcher>(folderPath); //throw FileError
    auto fetch = [&] { return watcher->fetchChanges([] {}, std::chrono::milliseconds(10)); }; //throw FileError
    /*  Windows has to tell the watcher how the removal ended. Without that it would give up after 20 s (DRIVE_REMOVAL_TIME_LIMIT in dir_watcher_win.cpp),
        counted from the start of the removal => clearly less                                                                               */
    auto waitForUnavailable = [&](std::chrono::steady_clock::time_point removalStart)
    {
        for (;;)
        {
            const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - removalStart;
            if (elapsed > std::chrono::seconds(15))
                return false;
            for (const DirWatcher::Change& change : fetch())
                if (change.type == DirWatcher::ChangeType::baseFolderUnavailable)
                {
                    std::cout << "   unavailable after " << elapsed.count() << " s" << std::endl;
                    return true;
                }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    };
    auto removalStart = std::chrono::steady_clock::now();

    //another program that doesn't let go: the drive stays, and the watcher tells that it has to be started again
    {
        const HANDLE hDir = ::CreateFileW(toWinApiPath(folderPath).c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
        CHECK(hDir != INVALID_HANDLE_VALUE);
        ZEN_ON_SCOPE_EXIT(::CloseHandle(hDir));

        const std::wstring veto = safelyRemove(volume.getDrive()); //throw SysError
        std::cout << "   with an open folder: " << utfTo<std::string>(veto) << std::endl;
        CHECK(!veto.empty());
    }
    CHECK(waitForUnavailable(removalStart));
    CHECK(pathExists(folderPath));

    watcher = std::make_unique<DirWatcher>(folderPath); //throw FileError
    writeFile(appendPath(folderPath, "file"), "x");
    bool changeSeen = false;
    for (int i = 0; i < 100 && !changeSeen; ++i, std::this_thread::sleep_for(std::chrono::milliseconds(50)))
        for (const DirWatcher::Change& change : fetch())
            changeSeen = changeSeen || change.type == DirWatcher::ChangeType::create;
    CHECK(changeSeen);

    //only watched: the drive can be removed
    removalStart = std::chrono::steady_clock::now();
    const std::wstring veto = safelyRemove(volume.getDrive()); //throw SysError
    CHECK(veto.empty());
    if (!veto.empty())
        std::cerr << "      " << utfTo<std::string>(veto) << std::endl;
    CHECK(waitForUnavailable(removalStart));
    CHECK(!pathExists(folderPath));
    if (veto.empty())
        volume.detachRemoved(); //throw SysError
}


TEST_CASE(windowsPrivilege)
{
    //what shutdownSystem() and suspendSystem() need first. Never call those two in a test!
    CHECK_NO_THROW(impl::PrivilegeGuard(L"SeShutdownPrivilege"));
    CHECK_THROWS(SysError, impl::PrivilegeGuard(L"SeNoSuchPrivilege")); //ERROR_NO_SUCH_PRIVILEGE
    if (!wineLacks("privileges that the user doesn't have"))
        CHECK_THROWS(SysError, impl::PrivilegeGuard(L"SeTcbPrivilege")); //"Act as part of the operating system": services only => ERROR_NOT_ALL_ASSIGNED
}


TEST_CASE(windowsEscapeCommandArg)
{
    /*  escapeCommandArg() through cmd.exe to a program that prints the arguments it gets (zen_test --print-args, see main.cpp), called
        directly and by a .cmd file that passes %* on, for which cmd.exe parses the arguments a second time: each accepted argument
        must arrive byte for byte, each refused one must throw before anything runs. The programs are in a folder whose name needs
        quoting and escaping as well. A command that gets out of an argument would print INJECTED, a redirection create a file.  */
    //Wine's cmd.exe (its own implementation) doesn't find a program whose name has a % taken out of the quotes ("...\"^%\"..."); Windows' does
    const Zstring exeDir = appendPath(testDir, wineLacks("a program name with \"^%\" for cmd.exe (Wine's cmd.exe)") ?
                                      "dir with blanks & (parens) !x!" : "dir with blanks & (parens) 50% !x!");
    createDirectory(exeDir);
    CHECK_NO_THROW(copyNewFile(getProcessPath(), appendPath(exeDir, "zen test.exe"), nullptr));
    writeFile(appendPath(exeDir, "pass on.cmd"),      "@\"%~dp0zen test.exe\" --print-args %*\r\n");
    writeFile(appendPath(exeDir, "call pass on.cmd"), "@call \"%~dp0pass on.cmd\" %*\r\n");

    const Zstring runExe       = escapeCommandArg(appendPath(exeDir, "zen test.exe")) + " --print-args"; //throw SysError
    const Zstring runExeAnsi   = escapeCommandArg(appendPath(exeDir, "zen test.exe")) + " --print-ansi-args"; //
    const Zstring runBatch     = escapeCommandArg(appendPath(exeDir, "pass on.cmd"));                    //
    const Zstring runBatchCall = escapeCommandArg(appendPath(exeDir, "call pass on.cmd"));               //

    //redirections create their file in the current folder
    const fs::path workingDirBefore = fs::current_path();
    fs::current_path(fs::path(utfTo<std::wstring>(testDir))); //not toPath(): cmd.exe doesn't start in a "\\?\" folder
    ZEN_ON_SCOPE_EXIT(fs::current_path(workingDirBefore));

    auto getOutput = [](Zstring cmdLine, const std::vector<Zstring>& args) -> std::pair<int, Zstring> //throw SysError
    {
        for (const Zstring& arg : args)
            cmdLine += ' ' + escapeCommandArg(arg); //throw SysError
        return consoleExecute(cmdLine, 60'000); //throw SysError, SysErrorTimeOut
    };

    auto printArgs = [&](const Zstring& cmdLine, const std::vector<Zstring>& args) -> std::vector<Zstring> //throw SysError
    {
        const auto [exitCode, output] = getOutput(cmdLine, args); //throw SysError
        if (exitCode != 0)
            throw SysError(L"exit code " + numberTo<std::wstring>(exitCode) + L": " + utfTo<std::wstring>(output));

        std::vector<Zstring> received;
        split(output, '\n', [&](ZstringView line)
        {
            line = trimCpy(line);
            if (line.empty())
                return;
            if (line == "ARG") //an empty argument (trimmed)
            {
                received.push_back(Zstring());
                return;
            }
            if (!startsWith(line, "ARG "))
            {
                received.push_back("UNEXPECTED OUTPUT: " + Zstring(line)); //e.g. from a command that cmd.exe ran instead
                return;
            }
            auto hexValue = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
            Zstring decoded;
            for (size_t i = 4; i + 1 < line.size(); i += 2)
                decoded += static_cast<char>(hexValue(line[i]) * 16 + hexValue(line[i + 1]));
            received.push_back(decoded);
        });
        return received;
    };

    std::vector<std::vector<Zstring>> accepted //command lines with one or more arguments
    {
        {"plain"}, {"with blank"}, {"  "}, {"\t"}, {""}, {";,="}, {"'"}, {"a'b c'd"}, {"@echo"}, {":a"}, {"/?"},
        {"&"}, {"|"}, {"^"}, {"^^"}, {"a^b"}, {"<>"}, {"( )"}, {"!"}, {"!PATH!"}, {"a&echo INJECTED&.txt"}, {"&echo INJECTED&"}, {"^&echo INJECTED&"}, {"|echo INJECTED"},
        {"a\\"}, {"a\\\\"}, {"C:\\dir with blank\\"}, {"\\\\server\\share\\"}, {"C:\\a&echo INJECTED&\\"},
        {"d\xC3\xA9j\xC3\xA0 vu"}, {"\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E"}, {"\xF0\x9F\x98\x80"}, {"a\xC2\xA0" "b"},
        {"\xE2\x80\x9C&echo INJECTED&\xE2\x80\x9D"}, //LEFT/RIGHT DOUBLE QUOTATION MARK: no " in any code page
        {"a\xEF\xBC\xBC" "b"}, {"\xEF\xBC\xBC" "a", "b c"}, //FULLWIDTH REVERSE SOLIDUS: a backslash in the ANSI code page, harmless if no quote follows
        {"a\x0B" "b"}, {"a\x0C" "b"}, {"a\x1A&echo INJECTED&"}, {"a\x7F" "b"}, //control characters: only in remote names
        //percent expansion: %NAME%, search and replace, substrings, batch file parameters
        {"%"}, {"%%"}, {"50% off"}, {"a%b%c"}, {"%PATH%"}, {"%ZEN_TEST_VAR%"}, {"%%OS%%"}, {"^%PATH^%"}, {"%=ExitCode%"}, {"%1"}, {"%*"}, {"%~1"}, {"%~dp0"},
        {"%OS:a=b%"}, {"%OS:~0,1%"}, {"%cd:~,%"}, {"%CMDCMDLINE%"}, {"%CMDCMDLINE:~0,1%&echo INJECTED&"}, {"%CMDCMDLINE:x=%&echo INJECTED&"},
        //an undefined variable: batch files remove %x: together with a quote after the %, the rest would be outside of quotes ("call")
        {"%x:>injected.txt"}, {"%x:>>injected.txt"}, {"%x:<nofile"}, {"%x:<nofile >injected.txt"}, {"%x: 2>injected.txt"}, {"%x:^>injected.txt"}, {"a%x:>injected.txt %y:"},
        {"%x:|echo INJECTED"}, {"%x:||echo INJECTED"}, {"%x:&echo INJECTED"}, {"%x:&&echo INJECTED"}, {"%x:^&echo INJECTED"}, {"%x:)&echo INJECTED"}, {"%x:%y:&echo INJECTED"}, {"%x:>injected.txt&echo INJECTED"},
        {"x&echo INJECTED %CMDCMDLINE:x=%"}, {"100%&echo INJECTED&"}, {"a%b:&echo INJECTED&"}, {"%:&echo INJECTED&"}, {"a%\\"}, {"\\%"}, {"a\\%b\\"},
        //a % and a : of different arguments
        {"C:\\50% off", "C:\\x&echo INJECTED&"}, {"C:\\50% off", "C:\\100% x&echo INJECTED&"}, {"%OS", "OS%"},
    };
    //Wine's cmd.exe keeps the caret of ^%, and expands what a .cmd file gets for %* once more: those arguments only on Windows
    if (wineLacks("arguments with % through cmd.exe (Wine's cmd.exe keeps ^ before % and expands %* again)"))
        std::erase_if(accepted, [](const std::vector<Zstring>& args) { return std::any_of(args.begin(), args.end(), [](const Zstring& arg) { return contains(arg, '%'); }); });

    //all of them at once, in one command line
    std::vector<Zstring> allArgs;
    for (const std::vector<Zstring>& args : accepted)
        append(allArgs, args);
    accepted.push_back(allArgs);

    for (const std::vector<Zstring>& args : accepted)
    {
        std::string argsText;
        for (const Zstring& arg : args)
            argsText += (argsText.empty() ? "" : ", ") + toPrintable(arg);

        for (const Zstring& cmdLine : {runExe, runBatch})
            try
            {
                const std::vector<Zstring> received = printArgs(cmdLine, args); //throw SysError
                CHECK(received == args);
                if (received != args)
                    for (const Zstring& arg : received)
                        reportFailure(__FILE__, __LINE__, (cmdLine == runExe ? ".exe: " : ".cmd: ") + argsText + " arrived as " + toPrintable(arg));
            }
            catch (const SysError& e) { reportFailure(__FILE__, __LINE__, argsText + ": " + utfTo<std::string>(e.toString())); }

        //a program with main(char**): not every character arrives, but no argument is split or joined with the next one
        try
        {
            const std::vector<Zstring> received = printArgs(runExeAnsi, args); //throw SysError
            CHECK_EQUAL(received.size(), args.size());
        }
        catch (const SysError& e) { reportFailure(__FILE__, __LINE__, argsText + ": " + utfTo<std::string>(e.toString())); }

        //"call" expands % and doubles ^ once more, nothing can prevent that: arguments may arrive changed, but nothing may run
        try
        {
            const auto [exitCode, output] = getOutput(runBatchCall, args); //throw SysError
            CHECK(!startsWith(output, "INJECTED") && !contains(output, "\nINJECTED"));
        }
        catch (const SysError& e) { reportFailure(__FILE__, __LINE__, argsText + ": " + utfTo<std::string>(e.toString())); }

        for (const fs::directory_entry& entry : fs::directory_iterator(toPath(testDir)))
            if (toZ(entry.path().filename()) != getItemName(exeDir))
            {
                reportFailure(__FILE__, __LINE__, argsText + ": created the file " + toPrintable(toZ(entry.path().filename())));
                fs::remove(entry.path());
            }
    }

    //quotation marks are refused, whatever is around them. The first group ran the command before that was so:
    const std::vector<Zstring> refused
    {
        "x\"&echo INJECTED&\".txt",               //through a .cmd file: \" ends cmd.exe's quoted state when it parses the argument again
        "\"x&echo INJECTED %CMDCMDLINE:x=%",      //%CMDCMDLINE% is the command line itself: replacing x by ^ in it frees the &
        "\"x&echo INJECTED& %CMDCMDLINE:x=%",     //
        "\"%OS:a=b%", "\"%OS%", "\"%OS:~0,1%",    //arrived expanded
        "\"", "\"\"", "a\"b", "\"a b\"", "\\\"", "a\\\"b", "\"&echo INJECTED&\"", "\"%PATH%\"", "a\"",
    };
    for (const Zstring& arg : refused)
        try
        {
            (void)getOutput(runExe, {arg}); //throw SysError
            reportFailure(__FILE__, __LINE__, "not refused: " + toPrintable(arg));
        }
        catch (const SysError& e) { CHECK(contains(e.toString(), L"quotation mark")); } //by escapeCommandArg(): there is no command line to run yet

    //characters that Windows' conversion to the ANSI code page turns into " or \: a program with main(char**) would get "x", "--option"
    //(argument injection). In East Asian code pages and UTF-8 they are kept or lost, but not turned into " => accepted
    const UINT ansiCodePage = ::GetACP();
    if ((1250 <= ansiCodePage && ansiCodePage <= 1258) || ansiCodePage == 874)
    {
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xEF\xBC\x82 \xEF\xBC\x82--option")); //FULLWIDTH QUOTATION MARK
        CHECK_THROWS(SysError, (void)escapeCommandArg("\xEF\xBC\x82"));
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xEF\xBC\xBC"));     //FULLWIDTH REVERSE SOLIDUS before the closing quote
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xEF\xBC\xBC\\"));   //...in a run of backslashes
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\\\xEF\xBC\xBC%y")); //...before a quote that takes out a %
    }
    if (ansiCodePage == 1250 || ansiCodePage == 1252)
    {
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xCA\xBA --option"));  //MODIFIER LETTER DOUBLE PRIME
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xCC\x8E --option"));  //COMBINING DOUBLE VERTICAL LINE ABOVE
        CHECK_THROWS(SysError, (void)escapeCommandArg("x\xE2\x88\x96"));      //SET MINUS
    }

    //line breaks can't pass cmd.exe: consoleExecute() refuses instead of running a cut command
    CHECK_THROWS(SysError, (void)getOutput(runExe, {"a\nb"}));
    CHECK_THROWS(SysError, (void)getOutput(runExe, {"a\r&echo INJECTED&"}));
    CHECK_THROWS(SysError, (void)consoleExecute("echo a\r\necho b", 60'000));

    //longer than cmd.exe's limit (8191 characters): an error, not a cut command
    if (!wineLacks("cmd.exe's limit for the length of a command line (Wine's cmd.exe has none)"))
    {
        const auto [exitCode, output] = getOutput(runExe, {Zstring(9000, 'a')}); //throw SysError
        CHECK(exitCode != 0 && !contains(output, "ARG"));

        //...and one that gets too long only in a .cmd file, when it replaces %*
        const Zstring padding(1000, 'b');
        writeFile(appendPath(exeDir, "pass on long.cmd"), "@\"%~dp0zen test.exe\" --print-args " + utfTo<std::string>(padding) + " %*\r\n");
        const Zstring runBatchLong = escapeCommandArg(appendPath(exeDir, "pass on long.cmd")); //throw SysError
        const Zstring longArg(7600, 'a');

        CHECK(printArgs(runBatch,     {longArg}) == std::vector<Zstring>({longArg}));          //throw SysError; short enough for the first parse
        CHECK(printArgs(runBatchLong, {"short"}) == std::vector<Zstring>({padding, "short"})); //

        const auto [exitCodeLong, outputLong] = getOutput(runBatchLong, {longArg}); //throw SysError
        CHECK(exitCodeLong != 0 && !contains(outputLong, "ARG"));
    }
}


//a program started without cmd.exe gets its arguments as they are
TEST_CASE(windowsStartProcess)
{
    const Zstring resultPath = appendPath(testDir, "result & more.txt");
    const std::vector<Zstring> args{"simple", "with blank", "", "a\"b", "a\\\"b", "ends with \\", "\\\\server\\share\\", "a&echo x", "%PATH%", "^|<>", "Ünïcödé 名前", "two\nlines"};
    std::vector<Zstring> argsAll{"--write-args", resultPath};
    argsAll.insert(argsAll.end(), args.begin(), args.end());

    startProcess(getProcessPath(), argsAll); //throw FileError, SysError
    for (int i = 0; i < 200 && !pathExists(resultPath); ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(50));

    CHECK(pathExists(resultPath));
    std::string expected;
    for (const Zstring& arg : args)
        expected += std::string(arg.begin(), arg.end()) + '\0';
    CHECK_EQUAL(readFile(resultPath), expected);

    CHECK_THROWS(SysError, startProcess(appendPath(testDir, "missing.exe"), {}));
    CHECK_THROWS(SysError, startProcess(getProcessPath(), {Zstring("a\0b", 3)}));
}


TEST_CASE(windowsShowInFileManager)
{
    CHECK_THROWS(FileError, showInFileManager(appendPath(testDir, "missing")));

    if (wineLacks("File Explorer (SHOpenFolderAndSelectItems)"))
        return;
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: opens File Explorer windows (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    const Zstring folderPath = appendPath(getTempFolderPath(), Zstr("zen test, 100% & more")); //not in testDir: File Explorer keeps it open
    createDirectoryIfMissingRecursion(folderPath); //throw FileError
    for (const char* name : {"a,b.txt", "100%PATH%.txt", "a&echo x&.txt", "a b.txt"})
    {
        writeFile(appendPath(folderPath, name), "x");
        CHECK_NO_THROW(showInFileManager(appendPath(folderPath, name))); //throw FileError
    }
}


//a program "Photos.exe" next to the folder "Photos": opening the folder must not start the program
TEST_CASE(windowsOpenItem)
{
    CHECK_THROWS(FileError, openWithDefaultApp(appendPath(testDir, "missing")));
    for (const char* url : {"", "C:\\Windows", "C:/Windows", "C://Windows", "\\\\server\\share", "calc.exe", "folder\\a://b", "https://host/a\nb"})
        CHECK_THROWS(FileError, openUrl(url));

    if (wineLacks("opening items with the shell (ShellExecuteEx)"))
        return;
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: opens File Explorer windows (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    const Zstring rootPath = appendPath(getTempFolderPath(), Zstr("zen test open")); //not in testDir: File Explorer keeps it open
    createDirectoryIfMissingRecursion(appendPath(rootPath, "Photos")); //throw FileError
    writeFile(appendPath(rootPath, "report"), "no program");
    for (const char* name : {"Photos.exe", "report.exe"})
        fs::copy_file(toPath(getProcessPath()), toPath(appendPath(rootPath, name)), fs::copy_options::overwrite_existing);

    const Zstring markerPath = appendPath(testDir, "marker.txt");
    CHECK(::SetEnvironmentVariableW(L"ZEN_TEST_MARKER", utfTo<std::wstring>(markerPath).c_str()));
    ZEN_ON_SCOPE_EXIT(::SetEnvironmentVariableW(L"ZEN_TEST_MARKER", nullptr));

    auto programStarted = [&](int waitMs)
    {
        for (int i = 0; i < waitMs / 50 && !pathExists(markerPath); ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        const bool started = pathExists(markerPath);
        if (started)
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(500)); //let the program close the file
            fs::remove(toPath(markerPath));
        }
        return started;
    };
    auto openByPath = [](const Zstring& itemPath) //what openWithDefaultApp() must not do
    {
        const std::wstring itemPathW = utfTo<std::wstring>(itemPath);
        SHELLEXECUTEINFOW execInfo = {};
        execInfo.cbSize = sizeof(execInfo);
        execInfo.fMask  = SEE_MASK_NOASYNC | SEE_MASK_FLAG_NO_UI;
        execInfo.lpFile = itemPathW.c_str();
        execInfo.nShow  = SW_SHOWNORMAL;
        ::ShellExecuteExW(&execInfo);
    };
    //the test sees a started program, and the shell does start the wrong one
    const auto startTime = std::chrono::steady_clock::now();
    openWithDefaultApp(appendPath(rootPath, "Photos.exe")); //throw FileError
    CHECK(programStarted(60'000)); //a new program: may be checked for viruses first
    const int startMs = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - startTime).count());
    std::cout << "   program started after " << startMs << " ms" << std::endl;
    const int waitMs = std::max(5000, 2 * startMs); //long enough to see that no program is started
    for (const char* name : {"Photos", "report"})
    {
        openByPath(appendPath(rootPath, name));
        const bool started = programStarted(waitMs);
        std::cout << "   by path, \"" << name << "\": " << (started ? "the program next to it was started" : "no program started") << std::endl;
        if (std::string(name) == "Photos")
            CHECK(started);
    }

    //our window is frozen as long as the call takes
    auto openByItemId = [&](const char* name) //throw FileError
    {
        std::atomic<bool> returned = false;
        std::thread watchdog([&]
        {
            for (int i = 0; i < 300 && !returned; ++i)
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            if (!returned)
            {
                std::cerr << "FAILED: openWithDefaultApp(\"" << name << "\") does not return" << std::endl;
                std::_Exit(1);
            }
        });
        ZEN_ON_SCOPE_EXIT(returned = true; watchdog.join());
        openWithDefaultApp(appendPath(rootPath, name)); //throw FileError
    };
    CHECK_NO_THROW(openByItemId("Photos")); //throw FileError
    CHECK(!programStarted(waitMs));
    try { openByItemId("report"); /*throw FileError*/ } //no program for files without extension: an error, or Windows asks
    catch (const FileError& e) { std::cout << "   " << utfTo<std::string>(e.toString()) << std::endl; }
    CHECK(!programStarted(waitMs));
}


TEST_CASE(windowsMarkOfTheWeb)
{
    const Zstring filePath = appendPath(testDir, "a & b.exe");
    writeFile(filePath, "content");
    setFileTime(filePath, 1'600'000'000, ProcSymlink::follow); //throw FileError

    if (wineLacks("alternate data streams"))
        return;
    setMarkOfTheWeb(filePath); //throw FileError
    CHECK_EQUAL(readFile(filePath + ":Zone.Identifier"), std::string("[ZoneTransfer]\r\nZoneId=3\r\n"));
    CHECK_EQUAL(readFile(filePath), std::string("content"));
    CHECK_EQUAL(getModTime(filePath), time_t(1'600'000'000));
    CHECK_THROWS(FileError, setMarkOfTheWeb(appendPath(testDir, "missing folder\\file")));
}


TEST_CASE(windowsSpecialFolders)
{
    CHECK_EQUAL(getResolvedFilePath("%csidl_Desktop%\\a\\b"), appendPath(*getSpecialFolder("csidl_Desktop"), "a\\b"));
    CHECK_EQUAL(getResolvedFilePath(" %CSIDL_documents%/a "), appendPath(*getSpecialFolder("csidl_Documents"), "a"));
    CHECK_EQUAL(expandMacros("x %csidl_Resources% %csidl_unknown% y"), "x " + *getSpecialFolder("csidl_Resources") + " %csidl_unknown% y");

    //names of FreeFileSync 7.6 and of the manual
    for (const char* name : {"Desktop", "PublicDesktop", "Favorites", "MyDocuments", "PublicDocuments", "MyMusic", "PublicMusic", "MyPictures", "PublicPictures", "MyVideos", "PublicVideos",
                             "Nethood", "Programs", "PublicPrograms", "Resources", "StartMenu", "PublicStartMenu", "Startup", "PublicStartup", "Templates", "PublicTemplates",
                             "Downloads", "PublicDownloads", "QuickLaunch", "Documents", "Music", "Pictures", "Videos"})
    {
        if (std::string(name) == "QuickLaunch" && wineLacks("the folder Quick Launch"))
            continue;
        const std::optional<Zstring> folderPath = getSpecialFolder(Zstring("csidl_") + name);
        CHECK(folderPath && parsePathComponents(*folderPath));
        if (!folderPath)
            std::cerr << "      csidl_" << name << std::endl;
    }
    CHECK(getSpecialFolder("csidl_MyDocuments") == getSpecialFolder("csidl_Documents"));
    CHECK(!getSpecialFolder("csidl_"));
    CHECK(!getSpecialFolder("csidl_unknown"));

    const Zstring filePath = appendPath(*getSpecialFolder("csidl_Desktop"), "file.txt");
    const std::vector<Zstring> aliases = getPathPhraseAliases(filePath);
    CHECK(std::find(aliases.begin(), aliases.end(), "%csidl_Desktop%\\file.txt") != aliases.end());
    for (const Zstring& alias : aliases)
        CHECK_EQUAL(getResolvedFilePath(alias), filePath);

    //not found: a path that can't be accessed, never one below the current folder
    CHECK_EQUAL(getResolvedFilePath("%csidl_unknown%\\a"), Zstring("?:\\%csidl_unknown%\\a"));
    CHECK_EQUAL(getResolvedFilePath("[zen no such volume]\\a"), Zstring("?:\\[zen no such volume]\\a"));
    CHECK_EQUAL(getResolvedFilePath("[]\\a"), Zstring("?:\\[]\\a"));
    CHECK_EQUAL(getResolvedFilePath("[a"),    Zstring("?:\\[a"));
    CHECK(contains(getUnresolvedPathError("%csidl_unknown%\\a"), L"%csidl_unknown%"));
    //how the drives of this computer are found; Wine doesn't always have a GUID for Z:, and can't read a name through the device path
    const impl::VolumeApi api = impl::setVolumeApi({});
    impl::setVolumeApi(api);
    bool allHaveGuid = true;
    for (const impl::LocalDrive& drive : api.getDrives())
    {
        const bool haveGuid = startsWith(drive.volumePath, L"\\\\?\\Volume{");
        std::cout << "   " << (drive.rootPath.empty() ? "no letter," : utfTo<std::string>(drive.rootPath)) << (haveGuid ? " volume GUID" : drive.volumePath.empty() ? " not known" : " device path");
        if (!drive.volumePath.empty())
        {
            const auto startTime = std::chrono::steady_clock::now();
            const impl::VolumeInfo info = api.readVolumeInfo(drive.volumePath);
            std::cout << ", error code " << info.ec << (info.removable ? ", removable" : "") << ", " << std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - startTime).count() << " ms";
        }
        std::cout << std::endl;
        if (!drive.rootPath.empty())
            allHaveGuid = allHaveGuid && haveGuid;
    }
    if (allHaveGuid || !wineLacks("a volume GUID for each drive"))
    {
        CHECK_EQUAL(getResolvedFilePath("[zen no such volume]\\a"), Zstring("?:\\[zen no such volume]\\a"));
        CHECK(contains(getUnresolvedPathError("[zen no such volume]\\a"), L"no local drive with the volume name \"zen no such volume\""));
    }
}


SANDBOX_TEST_CASE(windowsVolumeName)
{
    if (wineLacks("virtual hard disks: paths by volume name"))
        return;
    if (const char* allowed = std::getenv("ZEN_TEST_VHD"); !allowed || std::string(allowed) != "1")
    {
        std::cout << "   SKIPPED: attaches virtual hard disks (ZEN_TEST_VHD=1 is not set)" << std::endl;
        return;
    }
    TestVolume volume(testDir, 40, "ntfs", "Zen & Test 1"); //throw SysError
    const Zstring drive = volume.getDrive();
    const Zstring folderPath = drive + "a\\b";

    for (const char* phrase : {"[Zen & Test 1]\\a\\b", "[ZEN & test 1]\\a\\b", "[Zen & Test 1]:\\a\\b", "[Zen & Test 1]a\\b", "  [Zen & Test 1]/a/b "})
        CHECK_EQUAL(getResolvedFilePath(phrase), folderPath);
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]"),   drive);
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\"), drive);
    CHECK_EQUAL(getResolvedFilePath("C:\\[Zen & Test 1]\\a"), Zstring("C:\\[Zen & Test 1]\\a")); //only at the beginning

    //a volume can be read through its GUID and, if it has none, through its device: the same answer. When it is gone, neither leads to another one
    const impl::VolumeApi api = impl::setVolumeApi({});
    impl::setVolumeApi(api);
    std::wstring guidPath;
    for (const impl::LocalDrive& d : api.getDrives())
        if (utfTo<Zstring>(d.rootPath) == drive)
            guidPath = d.volumePath;
    CHECK(startsWith(guidPath, L"\\\\?\\Volume{"));
    std::wstring device(1000, L'\0');
    CHECK(::QueryDosDeviceW(utfTo<std::wstring>(drive).substr(0, 2).c_str(), device.data(), static_cast<DWORD>(device.size())) != 0);
    const std::wstring devicePath = L"\\\\?\\GLOBALROOT" + std::wstring(device.c_str()) + L"\\";
    const impl::VolumeInfo volumeInfo = api.readVolumeInfo(guidPath);
    CHECK(volumeInfo.ec == ERROR_SUCCESS && volumeInfo.name == L"Zen & Test 1" && volumeInfo.serial != 0);
    CHECK(api.readVolumeInfo(devicePath) == volumeInfo);
    if (!(api.readVolumeInfo(devicePath) == volumeInfo))
        std::cerr << "      " << utfTo<std::string>(devicePath) << ": error code " << api.readVolumeInfo(devicePath).ec << std::endl;

    auto haveAlias = [&]
    {
        const std::vector<Zstring> aliases = getPathPhraseAliases(folderPath);
        return std::find(aliases.begin(), aliases.end(), "[Zen & Test 1]\\a\\b") != aliases.end();
    };
    CHECK(haveAlias());

    //another name for a folder of this drive: the same volume
    const auto freeLetter = [&]
    {
        for (char c = 'Z'; c >= 'D'; --c)
            if ((::GetLogicalDrives() & (1u << (c - 'A'))) == 0)
                return c;
        throw SysError(L"no free drive letter");
    }();
    createDirectory(drive + "a"); //throw FileError
    const std::wstring substDrive{static_cast<wchar_t>(freeLetter), L':'}, substTarget = utfTo<std::wstring>(drive + "a");
    CHECK(::DefineDosDeviceW(0, substDrive.c_str(), substTarget.c_str()));
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), folderPath);
    CHECK(::DefineDosDeviceW(DDD_REMOVE_DEFINITION, substDrive.c_str(), nullptr));

    //a drive that can't be read, or that has no GUID yet: may be the right one. A network drive isn't asked
    const std::pair<std::wstring /*device*/, std::wstring /*error*/> devices[]
    {
        {L"\\Device\\zen no such device",     L"The name of the volume " + substDrive + L"\\ cannot be read"},
        {L"\\Device\\HarddiskVolume987654",   L"The volume of the drive " + substDrive + L"\\ is not known"},
        {L"\\Device\\Mup\\zen-no-such-server\\share", L""},
        {L"\\Device\\zen no such redirector\\;" + substDrive + L"0\\server\\share", L""},
    };
    for (const auto& [device, error] : devices)
    {
        CHECK(::DefineDosDeviceW(DDD_RAW_TARGET_PATH, substDrive.c_str(), device.c_str()));
        CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), !error.empty() ? Zstring("?:\\[Zen & Test 1]\\a\\b") : folderPath);
        if (!error.empty())
            CHECK(contains(getUnresolvedPathError("[Zen & Test 1]\\a\\b"), error));
        CHECK(::DefineDosDeviceW(DDD_RAW_TARGET_PATH | DDD_REMOVE_DEFINITION, substDrive.c_str(), device.c_str()));
    }
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), folderPath);

    {
        TestVolume volume2(testDir, 41, "ntfs", "zen & test 1"); //two with this name: an error, whichever comes first
        CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), Zstring("?:\\[Zen & Test 1]\\a\\b"));
        const std::wstring error = getUnresolvedPathError("[Zen & Test 1]\\a\\b");
        CHECK(contains(error, L"Several volumes") && contains(error, utfTo<std::wstring>(drive)) && contains(error, utfTo<std::wstring>(volume2.getDrive())));
        CHECK(haveAlias()); //a field for a folder asks its own drive only; the alias leads to the error above, never to the wrong drive
    }
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), folderPath);

    volume.detach(); //throw SysError; e.g. a USB stick that RealTimeSync waits for
    CHECK(api.readVolumeInfo(guidPath)  .ec != ERROR_SUCCESS);
    CHECK(api.readVolumeInfo(devicePath).ec != ERROR_SUCCESS);
    CHECK_EQUAL(getResolvedFilePath("[Zen & Test 1]\\a\\b"), Zstring("?:\\[Zen & Test 1]\\a\\b"));
}


//drives that hang, fail, go away or are replaced while somebody asks for a volume name: never the wrong drive, a mirror job would delete files there
TEST_CASE(windowsVolumeNameIncomplete)
{
    struct Disk
    {
        std::wstring name{};
        DWORD ec = ERROR_SUCCESS;
        bool hangs = false; //doesn't answer as long as it is connected
        uint32_t serial = 1;
        bool removable = false;
        int questions = 0;
        int answers = 0;
    };
    struct Computer
    {
        std::map<int /*ID*/, Disk> disks; //also without drive letter: not connected
        std::map<wchar_t, int /*disk ID*/> letters;
        std::set<int /*disk ID*/> withoutLetter; //connected, too
        std::function<void(Computer& pc)> onSecondQuestion; //to the disk of F:, after E: has answered twice
        std::chrono::milliseconds secondAnswerDelay{};

        void connect(wchar_t letter, int id, const Disk& disk) { disks[id] = disk; letters[letter] = id; }
    };
    struct Fake //outlives the test: a thread may still be using it
    {
        std::mutex lock;
        std::condition_variable changed;
        Computer pc;
        bool finished = false;

        //like Windows: a drive letter ("E:\") leads to the disk that has it now, a volume path only to its own disk, and to nothing when it is gone
        std::optional<int> getDisk(const std::wstring& path) const
        {
            for (const auto& [letter, id] : pc.letters)
                if (path == getVolumePath(id) || path == std::wstring{letter, L':', L'\\'})
                    return id;
            for (const int id : pc.withoutLetter)
                if (path == getVolumePath(id))
                    return id;
            return {};
        }
        static std::wstring getVolumePath(int id) { return L"\\\\?\\Volume{" + numberTo<std::wstring>(id) + L"}\\"; }
    };
    auto fake = std::make_shared<Fake>();
    auto change = [&](const std::function<void(Computer& pc)>& f)
    {
        std::lock_guard dummy(fake->lock);
        f(fake->pc);
        fake->changed.notify_all();
    };
    auto questions = [&](int id) { std::lock_guard dummy(fake->lock); return fake->pc.disks[id].questions; };

    constexpr std::chrono::milliseconds timeLimit(1500);
    const impl::VolumeApi oldApi = impl::setVolumeApi({[fake]
    {
        std::lock_guard dummy(fake->lock);
        std::vector<impl::LocalDrive> drives;
        for (const auto& [letter, id] : fake->pc.letters)
            drives.push_back({{letter, L':', L'\\'}, id == 0 ? L"" : Fake::getVolumePath(id)});
        for (const int id : fake->pc.withoutLetter)
            drives.push_back({L"", Fake::getVolumePath(id)});
        return drives;
    },
    [fake](const std::wstring& path) -> impl::VolumeInfo
    {
        std::unique_lock dummy(fake->lock);
        if (const std::optional<int> id = fake->getDisk(path))
        {
            if (++fake->pc.disks[*id].questions == 2 && fake->pc.onSecondQuestion && fake->getDisk(L"F:\\") == id)
            {
                const int idE = fake->getDisk(L"E:\\").value_or(0);
                fake->changed.wait_for(dummy, std::chrono::seconds(1), [&] { return fake->pc.disks[idE].answers >= 2; });
                std::exchange(fake->pc.onSecondQuestion, nullptr)(fake->pc);
                fake->changed.notify_all();
                fake->changed.wait_for(dummy, std::exchange(fake->pc.secondAnswerDelay, {}), [&] { return fake->finished; });
            }
            fake->changed.wait(dummy, [&] { return fake->finished || fake->getDisk(path) != id || !fake->pc.disks[*id].hangs; }); //still before the name is read
        }
        const std::optional<int> idNow = fake->getDisk(path);
        if (!idNow)
            return {.ec = ERROR_PATH_NOT_FOUND};
        Disk& disk = fake->pc.disks[*idNow];
        ++disk.answers;
        fake->changed.notify_all();
        return disk.ec != ERROR_SUCCESS ? impl::VolumeInfo{.ec = disk.ec, .removable = disk.removable} : impl::VolumeInfo{.removable = disk.removable, .name = disk.name, .serial = disk.serial};
    }, timeLimit});
    ZEN_ON_SCOPE_EXIT(impl::setVolumeApi(oldApi); std::lock_guard dummy(fake->lock); fake->finished = true; fake->changed.notify_all());

    const Zstring phrase = "[Backup]\\mirror", unresolved = "?:\\[Backup]\\mirror", onE = "E:\\mirror";
    auto resolveTimed = [&](const Zstring& pathPhrase) -> std::pair<Zstring, std::chrono::steady_clock::duration>
    {
        const auto startTime = std::chrono::steady_clock::now();
        const Zstring path = getResolvedFilePath(pathPhrase);
        return {path, std::chrono::steady_clock::now() - startTime};
    };
    //C: System, E: Backup, G: without name
    enum { SYSTEM = 1, BACKUP, NAMELESS };
    int newId = 10;
    int diskIdF = 0; //another disk each time: a question to the last one may still be running
    auto reset = [&](const Disk& diskF)
    {
        change([&](Computer& pc)
        {
            pc.letters.clear();
            pc.withoutLetter.clear();
            pc.connect(L'C', SYSTEM,   {.name = L"System"});
            pc.connect(L'E', BACKUP,   {.name = L"Backup"});
            pc.connect(L'F', diskIdF = ++newId, diskF);
            pc.connect(L'G', NAMELESS, {});
        });
    };
    //all drives answer
    reset({.name = L"Other"});
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);
    CHECK_EQUAL(getResolvedFilePath("[Nobody]\\a"), Zstring("?:\\[Nobody]\\a"));

    //one hangs: the same name as E:, but nobody knows
    reset({.name = L"Backup", .hangs = true});
    {
        const auto [path, duration] = resolveTimed(phrase);
        CHECK_EQUAL(path, unresolved);
        CHECK(duration >= timeLimit - std::chrono::milliseconds(100));
    }
    //...still: it isn't asked, and waited for, again and again, not by several threads either
    for (int i = 0; i < 20; ++i)
    {
        const auto [path, duration] = resolveTimed(phrase);
        CHECK_EQUAL(path, unresolved);
        CHECK(duration < timeLimit / 2);
    }
    {
        std::vector<std::thread> threads;
        std::atomic<int> unresolvedCount = 0;
        for (int i = 0; i < 10; ++i)
            threads.emplace_back([&] { if (getResolvedFilePath(phrase) == unresolved) ++unresolvedCount; });
        for (std::thread& t : threads)
            t.join();
        CHECK_EQUAL(unresolvedCount.load(), 10);
    }
    CHECK_EQUAL(questions(diskIdF), 1);
    const std::wstring errorHangs = getUnresolvedPathError(phrase);
    CHECK(contains(errorHangs, L"F:\\ does not answer") && !contains(errorHangs, L"E:\\"));

    //an ordinary path: only its own drive, and not for long
    {
        const int questionsC = questions(SYSTEM), questionsG = questions(NAMELESS);
        const std::vector<Zstring> aliases = getPathPhraseAliases("E:\\mirror");
        CHECK(std::find(aliases.begin(), aliases.end(), phrase) != aliases.end());
        const auto startTime = std::chrono::steady_clock::now();
        const std::vector<Zstring> aliasesF = getPathPhraseAliases("F:\\mirror");
        CHECK(std::chrono::steady_clock::now() - startTime < timeLimit / 2);
        CHECK(std::none_of(aliasesF.begin(), aliasesF.end(), [](const Zstring& alias) { return startsWith(alias, '['); }));
        CHECK(questions(SYSTEM) == questionsC && questions(NAMELESS) == questionsG && questions(diskIdF) == 1);
    }

    //something happens while F:, a sleeping disk, is waking up
    auto resolveDuring = [&](const Disk& diskF, const std::function<void(Computer& pc)>& event)
    {
        reset(diskF);
        ++newId;
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); change(event); });
        const Zstring path = getResolvedFilePath(phrase);
        t.join();
        return path;
    };
    const Disk sleepingBackup{.name = L"Backup", .hangs = true};
    const Disk sleepingOther {.name = L"Other",  .hangs = true};
    const auto wakeUp = [&](Computer& pc) { pc.disks[diskIdF].hangs = false; };

    CHECK_EQUAL(resolveDuring(sleepingOther,  wakeUp), onE);
    CHECK_EQUAL(resolveDuring(sleepingBackup, wakeUp), unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"Several volumes"));

    //it comes back as another device, or another disk gets its letter: the first one may still come back, too
    CHECK_EQUAL(resolveDuring(sleepingBackup, [&](Computer& pc) { pc.connect(L'F', newId, {.name = L"Backup"}); }), unresolved);
    CHECK_EQUAL(resolveDuring(sleepingBackup, [&](Computer& pc) { pc.connect(L'F', newId, {.name = L"Backup", .hangs = true}); }), unresolved);
    CHECK_EQUAL(resolveDuring(sleepingBackup, [&](Computer& pc) { pc.connect(L'F', newId, {.name = L"Other"}); }), unresolved);
    //the reason is the one of the failed lookup, and there is no hint at the drive that may be the wrong one
    const std::wstring errorReplaced = getUnresolvedPathError(phrase);
    CHECK(contains(errorReplaced, L"F:\\ has just been removed or replaced") && !contains(errorReplaced, L"E:\\"));
    CHECK_EQUAL(getResolvedFilePath(phrase), onE); //it didn't come back
    CHECK(getUnresolvedPathError(phrase) == errorReplaced);

    //no other "Backup": another disk with this name has the letter for a moment
    reset(sleepingOther);
    change([](Computer& pc) { pc.disks[BACKUP].name = L"Archive"; pc.disks[NAMELESS].hangs = true; });
    {
        std::thread t([&]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            change([&](Computer& pc) { pc.connect(L'F', ++newId, {.name = L"Backup"}); });
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            change([&](Computer& pc) { pc.letters[L'F'] = diskIdF; pc.disks[diskIdF].hangs = false; });
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
            change([](Computer& pc) { pc.disks[NAMELESS].hangs = false; });
        });
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        t.join();
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        CHECK(contains(getUnresolvedPathError(phrase), L"no local drive"));
    }

    //...the same after F: has answered, while G: is still waking up
    auto resolveDuringG = [&](const std::function<void(Computer& pc)>& event)
    {
        reset({.name = L"Backup"});
        change([](Computer& pc) { pc.disks[NAMELESS].hangs = true; });
        ++newId;
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); change([&](Computer& pc) { event(pc); pc.disks[NAMELESS].hangs = false; }); });
        const Zstring path = getResolvedFilePath(phrase);
        t.join();
        return path;
    };
    CHECK_EQUAL(resolveDuringG([&](Computer& pc) { pc.connect(L'F', newId, {.name = L"Other"}); }), unresolved);
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);
    CHECK_EQUAL(resolveDuringG([&](Computer& pc) { pc.letters.erase(L'F'); }), unresolved);
    CHECK_EQUAL(resolveDuringG([&](Computer& pc) { pc.disks[diskIdF].name = L"Other"; pc.disks[diskIdF].serial = 2; }), unresolved); //another card in a card reader
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);
    CHECK_EQUAL(resolveDuringG([&](Computer& pc) { std::swap(pc.letters[L'E'], pc.letters[L'F']); pc.disks[diskIdF].name = L"Other"; }), unresolved);
    CHECK_EQUAL(getResolvedFilePath(phrase), Zstring("F:\\mirror"));

    //another card in the reader E:, which keeps its volume path, while C: is waking up; the first card was the only "Backup"
    const Disk card{.name = L"Backup", .serial = 1, .removable = true};
    auto resolveDuringC = [&](const Disk& newCard)
    {
        reset({.name = L"Other"});
        change([&](Computer& pc) { pc.disks[BACKUP] = card; pc.disks[SYSTEM].hangs = true; });
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); change([&](Computer& pc) { pc.disks[BACKUP] = newCard; pc.disks[SYSTEM].hangs = false; }); });
        const Zstring path = getResolvedFilePath(phrase);
        t.join();
        return path;
    };
    CHECK_EQUAL(resolveDuringC(card), onE);
    CHECK_EQUAL(resolveDuringC({.name = L"Photos", .serial = 2, .removable = true}), unresolved);
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"no local drive"));
    CHECK_EQUAL(resolveDuringC({.name = L"Backup", .serial = 2, .removable = true}), unresolved); //the same name: only the serial number tells
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);
    CHECK_EQUAL(resolveDuringC({.ec = ERROR_NOT_READY, .removable = true}), unresolved);

    //...the same during the second question
    for (const Disk& newCard : {Disk{.name = L"Photos", .serial = 2, .removable = true}, Disk{.name = L"Backup", .serial = 2, .removable = true}, Disk{.ec = ERROR_NOT_READY, .removable = true}})
    {
        reset({.name = L"Other"});
        change([&](Computer& pc) { pc.disks[BACKUP] = card; pc.onSecondQuestion = [newCard](Computer& pc2) { pc2.disks[BACKUP] = newCard; }; });
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        CHECK(contains(getUnresolvedPathError(phrase), L"E:\\ has just been removed or replaced"));
    }
    //...its letter gets another disk: the volume itself still answers
    reset({.name = L"Other"});
    change([&](Computer& pc) { pc.onSecondQuestion = [id = ++newId](Computer& pc2) { pc2.connect(L'E', id, {.name = L"Photos"}); pc2.withoutLetter.insert(BACKUP); }; });
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);

    //F:, empty at the first question, has got a second "Backup" at the second one
    const Disk emptyReader{.ec = ERROR_NOT_READY, .removable = true};
    auto insertBackup = [&](Computer& pc) { pc.disks[diskIdF] = {.name = L"Backup", .serial = 2, .removable = true}; };
    reset(emptyReader);
    change([&](Computer& pc) { pc.onSecondQuestion = insertBackup; });
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"F:\\ has just been removed or replaced"));

    //...and needs some time to read it
    reset(emptyReader);
    change([&](Computer& pc) { pc.onSecondQuestion = insertBackup; pc.secondAnswerDelay = std::chrono::milliseconds(500); });
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"F:\\ does not answer"));
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"Several volumes"));

    //a drive that is slow at the second question: nobody knows what it has now, whatever it has answered before
    reset({.name = L"Other"});
    change([&](Computer& pc) { pc.onSecondQuestion = [](Computer&) {}; pc.secondAnswerDelay = std::chrono::milliseconds(500); });
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    std::this_thread::sleep_for(std::chrono::milliseconds(700));
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);

    //a volume that has got no drive letter: counts if it has the name, and doesn't get in the way otherwise
    auto resolveWithout = [&](const Disk& disk)
    {
        reset({.name = L"Other"});
        change([&](Computer& pc) { pc.disks[++newId] = disk; pc.withoutLetter.insert(newId); });
        return resolveTimed(phrase);
    };
    CHECK_EQUAL(resolveWithout({.name = L"Backup"}).first, unresolved);
    CHECK(contains(getUnresolvedPathError(phrase), L"Several volumes") && contains(getUnresolvedPathError(phrase), L"E:\\, a volume without drive letter"));
    CHECK_EQUAL(resolveWithout({.name = L"Recovery"}).first, onE);
    CHECK_EQUAL(resolveWithout({.ec = ERROR_ACCESS_DENIED}).first, onE);
    {
        const auto [path, duration] = resolveWithout(sleepingBackup);
        CHECK_EQUAL(path, onE);
        CHECK(duration < timeLimit / 2);
    }

    //F: is just being removed when the drives are listed: its volume isn't known anymore
    reset({.name = L"Backup"});
    change([](Computer& pc) { pc.letters[L'F'] = 0; pc.disks[NAMELESS].hangs = true; });
    {
        std::thread t([&] { std::this_thread::sleep_for(std::chrono::milliseconds(300)); change([](Computer& pc) { pc.letters.erase(L'F'); pc.disks[NAMELESS].hangs = false; }); });
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        t.join();
        CHECK_EQUAL(getResolvedFilePath(phrase), onE);
    }

    //a new disk
    CHECK_EQUAL(resolveDuring(sleepingOther, [&](Computer& pc) { wakeUp(pc); pc.connect(L'H', newId, {.name = L"Backup"}); }), unresolved);
    CHECK_EQUAL(resolveDuring(sleepingOther, [&](Computer& pc) { wakeUp(pc); pc.connect(L'H', newId, {.name = L"Backup", .hangs = true}); }), unresolved);
    CHECK_EQUAL(resolveDuring(sleepingOther, [&](Computer& pc) { wakeUp(pc); pc.connect(L'H', newId, {.name = L"New"}); }), onE);
    CHECK_EQUAL(resolveDuring(sleepingOther, [&](Computer& pc) { wakeUp(pc); pc.connect(L'H', BACKUP, {.name = L"Backup"}); }), onE); //two letters for one volume

    //gone: maybe only for a moment
    CHECK_EQUAL(resolveDuring(sleepingBackup, [&](Computer& pc) { pc.letters.erase(L'F'); }), unresolved);
    CHECK_EQUAL(getResolvedFilePath(phrase), onE);

    //drives change all the time
    {
        reset({.name = L"Other"});
        std::atomic<bool> stop = false;
        std::thread t([&] { while (!stop) { change([&](Computer& pc) { pc.connect(L'H', ++newId, {.name = L"New"}); }); std::this_thread::sleep_for(std::chrono::microseconds(50)); } });
        const auto [path, duration] = resolveTimed(phrase);
        stop = true;
        t.join();
        CHECK(path == unresolved || path == onE); //two looks at the drives without a change in between: possible
        CHECK(duration < timeLimit + std::chrono::seconds(1));
    }

    //errors: "no disk in the drive" is an answer, if the drive can be empty. All others are not; a hard disk that isn't ready may be starting
    for (const DWORD ec : {ERROR_NOT_READY, ERROR_NO_MEDIA_IN_DRIVE})
    {
        reset({.ec = ec, .removable = true});
        CHECK_EQUAL(getResolvedFilePath(phrase), onE);
        reset({.ec = ec, .removable = false});
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        CHECK(contains(getUnresolvedPathError(phrase), L"F:\\ cannot be read"));
    }
    for (const DWORD ec : {ERROR_ACCESS_DENIED, ERROR_UNRECOGNIZED_VOLUME, ERROR_IO_DEVICE, ERROR_FILE_CORRUPT})
    {
        reset({.ec = ec});
        CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
        const std::wstring error = getUnresolvedPathError(phrase);
        CHECK(contains(error, L"F:\\ cannot be read") && contains(error, formatSystemError("GetVolumeInformation", ec)));
        CHECK(contains(error, L"F:\\") && !contains(afterFirst(error, L"F:\\", IfNotFoundReturn::none), L"F:\\")); //one reason for each drive
    }
    reset({});
    change([](Computer& pc) { pc.letters[L'F'] = 0; }); //Windows doesn't tell the volume
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);

    //an error that came too late: don't wait as long the next time
    reset({.ec = ERROR_IO_DEVICE, .hangs = true});
    CHECK_EQUAL(getResolvedFilePath(phrase), unresolved);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    change(wakeUp);
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    change([&](Computer& pc) { pc.disks[diskIdF].hangs = true; });
    {
        const auto [path, duration] = resolveTimed(phrase);
        CHECK_EQUAL(path, unresolved);
        CHECK(duration < timeLimit / 2);
    }
    change(wakeUp);

    //the name for a folder field: a hanging drive blocks the GUI once, not for each field
    change([&](Computer& pc) { pc.connect(L'F', ++newId, sleepingBackup); });
    {
        auto startTime = std::chrono::steady_clock::now();
        CHECK(getVolumeName("F:\\").empty());
        CHECK(std::chrono::steady_clock::now() - startTime >= std::chrono::milliseconds(400));

        startTime = std::chrono::steady_clock::now();
        for (int i = 0; i < 20; ++i)
            CHECK(getVolumeName("F:\\").empty());
        CHECK(std::chrono::steady_clock::now() - startTime < std::chrono::milliseconds(300));
        CHECK_EQUAL(questions(newId), 1);
    }
    CHECK_EQUAL(getVolumeName("E:\\"), Zstring("Backup"));

    //the unresolved path is no alias: it would stay unresolved when the volume is back
    CHECK(getPathPhraseAliases(unresolved) == std::vector<Zstring>{phrase});
    CHECK(getPathPhraseAliases("?:\\%csidl_x%\\a") == std::vector<Zstring>{"%csidl_x%\\a"});
}


TEST_CASE(windowsFormatNumber)
{
    CHECK_EQUAL(utfTo<std::string>(formatNumber(0)),  std::string("0")); //Wine made it an empty string
    CHECK_EQUAL(utfTo<std::string>(formatNumber(7)),  std::string("7"));
    CHECK(!contains(formatNumber(1234567), L'.') || !contains(formatNumber(1234567), L',')); //thousands separators at most, no decimal places
}
#endif
