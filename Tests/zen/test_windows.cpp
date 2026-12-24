// Windows-only behavior of zen: the Win32 path helper, read-only items, attributes, junctions, names Windows allows but UTF-8 can't
// hold, and escapeCommandArg() through cmd.exe. Other platforms have no counterpart of these (their tests are elsewhere).
//
// Attributes are read and set with Windows' own "attrib", junctions created with "mklink /J" (through consoleExecute(), a zen API),
// so that the checks don't depend on the code under test.

#include <zen/build_info.h>
#ifdef ZEN_WIN
#include <zen/file_access.h>
#include <zen/file_io.h>
#include <zen/file_traverser.h>
#include <zen/process_exec.h>
#include <zen/symlink_target.h>
#include <zen/scope_guard.h>
#include <zen/sys_info.h>
#include <zen/win.h>
#include "test.h"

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
#endif
