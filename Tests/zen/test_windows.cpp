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
#include <zen/sys_info.h>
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

    //a failed replace keeps the target's read-only attribute: the source doesn't exist
    CHECK_NO_THROW(setAttribs(target, "+r"));
    CHECK_THROWS(FileError, moveAndRenameItem(appendPath(testDir, "missing"), target, true));
    CHECK(hasAttrib(target, 'R'));
    CHECK_NO_THROW(removeFilePlain(target));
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
    /*  escapeCommandArg() through cmd.exe to a program that prints the arguments it gets (zen_test --print-args, see main.cpp): each
        must arrive byte for byte. The program is a copy in a folder whose name needs quoting and escaping as well.  */
    //Wine's cmd.exe (its own implementation) doesn't find a program whose name has a % taken out of the quotes ("...\"^%\"..."); Windows' does
    const Zstring exeDir = appendPath(testDir, wineLacks("a program name with \"^%\" for cmd.exe (Wine's cmd.exe)") ?
                                      "dir with blanks & (parens) !x!" : "dir with blanks & (parens) 50% !x!");
    createDirectory(exeDir);
    const Zstring exePath = appendPath(exeDir, "zen test.exe");
    CHECK_NO_THROW(copyNewFile(getProcessPath(), exePath, nullptr));

    auto printArgs = [&](const std::vector<Zstring>& args) -> std::vector<Zstring> //throw SysError
    {
        Zstring cmdLine = escapeCommandArg(exePath) + " --print-args";
        for (const Zstring& arg : args)
            cmdLine += ' ' + escapeCommandArg(arg);

        const auto [exitCode, output] = consoleExecute(cmdLine, 60'000); //throw SysError, SysErrorTimeOut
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

    std::vector<Zstring> hostileArgs
    {
        "plain", "with blank", "  ", "\t", "\"", "a\"b", "\"\"", "x\"&echo INJECTED&\".txt", "\"&echo INJECTED&\"",
        "&", "|", "^", "^^", "<>", "( )", "!", "!PATH!", "%PATH%", "%ZEN_TEST_VAR%", "%", "%%", "50% off", "a%b%c", "^%PATH^%",
        "\"%PATH%\"", ";,=", "a\\", "a\\\\", "\\\"", "a\\\"b", "C:\\dir with blank\\", "\\\\server\\share\\",
        "d\xC3\xA9j\xC3\xA0 vu", "\xE6\x97\xA5\xE6\x9C\xAC\xE8\xAA\x9E", "\xF0\x9F\x98\x80", "",
    };
    //Wine's cmd.exe keeps the caret of ^% and expands %VAR% where Windows' cmd.exe doesn't: those arguments only on Windows
    if (wineLacks("arguments with % through cmd.exe (Wine's cmd.exe keeps ^ before % and expands %VAR% after an escaped quote)"))
        std::erase_if(hostileArgs, [](const Zstring& arg) { return contains(arg, '%'); });
    for (const Zstring& arg : hostileArgs)
        try
        {
            const std::vector<Zstring> received = printArgs({arg}); //throw SysError
            CHECK_EQUAL(received.size(), static_cast<size_t>(1));
            if (received.size() == 1)
                CHECK_EQUAL(received[0], arg);
            else
                for (const Zstring& r : received)
                    reportFailure(__FILE__, __LINE__, "argument " + toPrintable(arg) + " arrived as " + toPrintable(r));
        }
        catch (const SysError& e) { reportFailure(__FILE__, __LINE__, "argument " + toPrintable(arg) + ": " + utfTo<std::string>(e.toString())); }

    //all of them at once, in one command line
    try
    {
        const std::vector<Zstring> received = printArgs(hostileArgs); //throw SysError
        CHECK(received == hostileArgs);
    }
    catch (const SysError& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); }

    //line breaks can't pass cmd.exe: consoleExecute() refuses instead of running a cut command
    CHECK_THROWS(SysError, (void)consoleExecute(escapeCommandArg(exePath) + " --print-args " + escapeCommandArg("a\nb"), 60'000));
    CHECK_THROWS(SysError, (void)consoleExecute("echo a\r\necho b", 60'000));
}
#endif
