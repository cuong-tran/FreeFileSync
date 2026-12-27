// A case-sensitive server on one side (memory_fs.h), a local folder on the other

#include <zen/build_info.h>
#include <zen/process_exec.h>
#include <zen/scope_guard.h>
#ifdef ZEN_WIN
    #include <zen/win.h>
#endif
#include "memory_fs.h"
#include "sync_test.h"

using namespace zen;
using namespace fff;
using namespace zentest;
using namespace synctest;


namespace
{
const time_t t0 = timeBase();
}


/*  Names that differ only in case on the server. Windows, macOS: one item for the local file system => a conflict (this fork's change in
    base/comparison.cpp), and nothing is copied, moved or deleted for them. Linux: two items on both sides, as in upstream's FreeFileSync  */
#if defined ZEN_WIN || defined ZEN_MAC
constexpr bool caseTwinsClash = true;
#else
constexpr bool caseTwinsClash = false;
#endif

using ServerItems = std::map<std::string, std::string>;

#define CHECK_SERVER(server, expected)                                                    \
    do {                                                                                  \
        const ServerItems items = (server)->list();                                       \
        CHECK(items == (expected));                                                       \
        if (items != (expected))                                                          \
            for (const auto& [path, content] : items)                                     \
                std::cerr << "      server: " << path << ": " << content << std::endl;    \
    } while (false)


//the twins must be reported before the synchronization, by name, and nothing else
void checkTwinsReported(const char* file, int line, const RunResult& res, const std::vector<std::string>& twins)
{
    ++checkCount;
    std::vector<std::string> conflictWarnings;
    for (const std::string& msg : res.warnings)
        if (contains(msg, "unresolved conflicts"))
            conflictWarnings.push_back(msg);

    bool success = res.conflicts == static_cast<int>(twins.size()) && conflictWarnings.size() == (twins.empty() ? 0 : 1);
    for (const std::string& name : twins)
        if (success)
            success = contains(conflictWarnings[0], "The name \"" + name + "\" is used by more than one item in the folder.");
    if (!success)
        reportFailure(file, line, "case twins not reported as expected, conflicts: " + std::to_string(res.conflicts) + '\n' + res.toString());
}
#define CHECK_TWINS_REPORTED(res, ...) checkTwinsReported(__FILE__, __LINE__, res, caseTwinsClash ? std::vector<std::string> __VA_ARGS__ : std::vector<std::string>{})


TEST_CASE(syncServerCaseTwinFolders) //different files in both folders
{
    const auto server = getMemServer("twinFolders");
    server->makeFile({"Docs", "upper.txt"}, "in Docs", t0);
    server->makeFile({"docs", "lower.txt"}, "in docs", t0);
    server->makeFile({"other", "file.txt"}, "other", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");

    const Tree expected = caseTwinsClash ? Tree
    {
        {"other",          {Entry::Type::folder}},
        {"other/file.txt", {Entry::Type::file, "other", t0}},
    } : Tree
    {
        {"Docs",           {Entry::Type::folder}},
        {"Docs/upper.txt", {Entry::Type::file, "in Docs", t0}},
        {"docs",           {Entry::Type::folder}},
        {"docs/lower.txt", {Entry::Type::file, "in docs", t0}},
        {"other",          {Entry::Type::folder}},
        {"other/file.txt", {Entry::Type::file, "other", t0}},
    };
    for (const SyncVariant variant : {SyncVariant::twoWay, SyncVariant::twoWay, SyncVariant::mirror, SyncVariant::update, SyncVariant::twoWay})
    {
        const RunResult res = runSync({.left = "mem:twinFolders", .right = local, .syncVar = variant});
        CHECK_NO_ERRORS(res);
        CHECK_TREES_EQUAL(readTree(local), expected);
        CHECK_SERVER(server, serverBefore); //nothing moved or deleted
        CHECK_TWINS_REPORTED(res, {"Docs", "docs"}); //not their content
        if (caseTwinsClash)
            CHECK(!res.allEqual);
    }
}


TEST_CASE(syncServerCaseTwinFoldersSameFile) //a file with the same name in both folders
{
    const auto server = getMemServer("twinSameFile");
    server->makeFile({"Docs", "f.txt"}, "content of Docs",  t0);
    server->makeFile({"docs", "f.txt"}, "content of docs!", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");
    for (int i = 0; i < 2; ++i)
    {
        const RunResult res = runSync({.left = "mem:twinSameFile", .right = local, .syncVar = SyncVariant::twoWay});
        CHECK_NO_ERRORS(res);
        CHECK_TWINS_REPORTED(res, {"Docs", "docs"});
        CHECK_EQUAL(readTree(local).size(), static_cast<size_t>(caseTwinsClash ? 0 : 4));
        CHECK_SERVER(server, serverBefore);
    }
}


TEST_CASE(syncServerCaseTwinOfMatchedFolder) //"docs" is in sync, "Docs" comes later
{
    const auto server = getMemServer("twinMatched");
    server->makeFile({"docs", "l.txt"}, "in docs", t0);
    const Zstring local = appendPath(testDir, "local");
    makeFile(local, "docs/l.txt", "in docs", t0);
    CHECK_NO_ERRORS(runSync({.left = "mem:twinMatched", .right = local, .syncVar = SyncVariant::twoWay}));

    server->makeFile({"Docs", "u.txt"}, "in Docs", t0);
    server->makeFile({"docs", "new.txt"}, "new", t0);
    const ServerItems serverBefore = server->list();
    for (const SyncVariant variant : {SyncVariant::twoWay, SyncVariant::mirror, SyncVariant::twoWay})
    {
        const RunResult res = runSync({.left = "mem:twinMatched", .right = local, .syncVar = variant});
        CHECK_NO_ERRORS(res);
        CHECK_TWINS_REPORTED(res, {"Docs"});
        Tree expected
        {
            {"docs",         {Entry::Type::folder}}, //the exact match is synchronized as always
            {"docs/l.txt",   {Entry::Type::file, "in docs", t0}},
            {"docs/new.txt", {Entry::Type::file, "new", t0}},
        };
        if (!caseTwinsClash)
        {
            expected["Docs"]       = {Entry::Type::folder};
            expected["Docs/u.txt"] = {Entry::Type::file, "in Docs", t0};
        }
        CHECK_TREES_EQUAL(readTree(local), expected);
        CHECK_SERVER(server, serverBefore);
    }
}


TEST_CASE(syncServerCaseTwinsNoExactMatch) //server: "docs" and "DOCS", local: "Docs", which a mirror must not delete, either
{
    if (!caseTwinsClash)
        return; //upstream's behavior: three different folders
    const auto server = getMemServer("twinNoMatch");
    server->makeFile({"docs", "1.txt"}, "1", t0);
    server->makeFile({"DOCS", "2.txt"}, "2", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFile(local, "Docs/3.txt", "3", t0);
    const Tree localBefore = readTree(local);
    for (const bool toServer : {false, true})
        for (const SyncVariant variant : {SyncVariant::mirror, SyncVariant::twoWay})
        {
            SyncCfg cfg{.left = "mem:twinNoMatch", .right = local, .syncVar = variant};
            if (toServer)
                std::swap(cfg.left, cfg.right);
            const RunResult res = runSync(cfg);
            CHECK_NO_ERRORS(res);
            CHECK_TWINS_REPORTED(res, {"docs", "DOCS", "Docs"});
            CHECK_TREES_EQUAL(readTree(local), localBefore);
            CHECK_SERVER(server, serverBefore);
        }
}


TEST_CASE(syncServerCaseTwinFilesVersioning) //both would be saved under the same name in the versioning folder
{
    const auto server = getMemServer("twinFiles");
    server->makeFile({"A.txt"}, "content of A", t0);
    server->makeFile({"a.txt"}, "content of a", t0);
    server->makeFile({"b.txt"}, "content of b", t0);
    server->makeFile({"gone folder", "X.txt"}, "content of X", t0); //the same below a folder that is on one side only
    server->makeFile({"gone folder", "x.txt"}, "content of x", t0);
    server->makeFile({"gone folder", "y.txt"}, "content of y", t0);
    const Zstring local    = appendPath(testDir, "local");
    const Zstring versions = appendPath(testDir, "versions");
    makeFolder(local, "");
    makeFolder(versions, "");

    for (int i = 0; i < 2; ++i)
    {
        const RunResult res = runSync({.left = local, .right = "mem:twinFiles", .deletion = DeletionVariant::versioning, .versioningFolder = versions});
        CHECK_NO_ERRORS(res);
        CHECK_TWINS_REPORTED(res, {"A.txt", "a.txt", "X.txt", "x.txt"});

        ServerItems expectedServer;
        Tree expectedVersions
        {
            {"b.txt",             {Entry::Type::file, "content of b", t0}},
            {"gone folder",       {Entry::Type::folder}},
            {"gone folder/y.txt", {Entry::Type::file, "content of y", t0}},
        };
        if (caseTwinsClash)
            expectedServer = {{"A.txt", "content of A"}, {"a.txt", "content of a"}, {"gone folder", "<folder>"},
                              {"gone folder|X.txt", "content of X"}, {"gone folder|x.txt", "content of x"}};
        else
            for (const std::string name : {"A", "a", "gone folder/X", "gone folder/x"})
                expectedVersions[name + ".txt"] = {Entry::Type::file, "content of " + name.substr(name.size() - 1), t0};
        CHECK_SERVER(server, expectedServer);
        CHECK_TREES_EQUAL(readTree(versions), expectedVersions);
    }
}


TEST_CASE(syncServerCaseTwinsBelowNewFolder) //on one side only: another code path (MergeSides::fillOneSide())
{
    const auto server = getMemServer("twinNested");
    server->makeFile({"new", "Docs", "1.txt"}, "1", t0);
    server->makeFile({"new", "docs", "2.txt"}, "2", t0);
    server->makeFile({"new", "File"}, "upper", t0);
    server->makeFile({"new", "file"}, "lower", t0);
    server->makeFile({"new", "ok.txt"}, "ok", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");
    for (int i = 0; i < 3; ++i)
    {
        const RunResult res = runSync({.left = "mem:twinNested", .right = local, .syncVar = SyncVariant::twoWay});
        CHECK_NO_ERRORS(res);
        CHECK_TWINS_REPORTED(res, {"Docs", "docs", "File", "file"});
        Tree expected
        {
            {"new",        {Entry::Type::folder}},
            {"new/ok.txt", {Entry::Type::file, "ok", t0}},
        };
        if (!caseTwinsClash)
        {
            expected["new/Docs"]       = expected["new/docs"] = {Entry::Type::folder};
            expected["new/Docs/1.txt"] = {Entry::Type::file, "1", t0};
            expected["new/docs/2.txt"] = {Entry::Type::file, "2", t0};
            expected["new/File"]       = {Entry::Type::file, "upper", t0};
            expected["new/file"]       = {Entry::Type::file, "lower", t0};
        }
        CHECK_TREES_EQUAL(readTree(local), expected);
        CHECK_SERVER(server, serverBefore);
    }
}


//a filter that deactivates folders must not hide the conflict, unless nothing in the folder matches
TEST_CASE(syncServerCaseTwinsAndFilter)
{
    const auto server = getMemServer("twinFilter");
    server->makeFile({"Docs", "1.txt"},          "1", t0);
    server->makeFile({"docs", "sub", "2.txt"},   "2", t0);
    server->makeFile({"Other", "1.bin"},         "large content", t0); //excluded by both filters
    server->makeFile({"other", "2.bin"},         "large content", t0);
    server->makeFile({"X.txt"},                  "x", t0);
    server->makeFile({"x.txt"},                  "large content", t0); //excluded by size only
    const ServerItems serverBefore = server->list();

    const FilterConfig nameFilter{.includeFilter = Zstr("*.txt")};
    const FilterConfig sizeFilter{.sizeMax = 5, .unitSizeMax = UnitSize::byte};
    for (const bool byName : {true, false})
        for (const SyncVariant variant : {SyncVariant::mirror, SyncVariant::twoWay})
        {
            const Zstring local = appendPath(testDir, byName ? "name" : "size") + (variant == SyncVariant::mirror ? "Mirror" : "TwoWay");
            makeFolder(local, "");
            for (int i = 0; i < 2; ++i)
            {
                const RunResult res = runSync({.left = "mem:twinFilter", .right = local, .syncVar = variant, .filter = byName ? nameFilter : sizeFilter});
                CHECK_NO_ERRORS(res);
                if (byName)
                    CHECK_TWINS_REPORTED(res, {"Docs", "docs", "X.txt", "x.txt"});
                else
                    CHECK_TWINS_REPORTED(res, {"Docs", "docs", "X.txt"});
                if (caseTwinsClash)
                    CHECK(readTree(local).empty());
                CHECK_SERVER(server, serverBefore);
            }
        }
}


//another kind of conflict, in a job with custom directions and nothing else to do: reported, too, if one side is a local folder on Windows or macOS
TEST_CASE(syncOtherConflictNothingElseToDo)
{
    const Zstring left  = appendPath(testDir, "left");
    const Zstring right = appendPath(testDir, "right");
    makeFile(left,  "same date.txt", "short",             t0);
    makeFile(right, "same date.txt", "a different size", t0);
    makeFile(left,  "equal.txt", "equal", t0);
    makeFile(right, "equal.txt", "equal", t0);

    const RunResult res = runSync({.left = left, .right = right, .syncVar = SyncVariant::custom});
    CHECK_NO_ERRORS(res);
    CHECK_EQUAL(res.conflicts, 1);
    CHECK_EQUAL(res.warnings.size(), static_cast<size_t>(caseTwinsClash ? 1 : 0)); //the same condition; Linux: upstream's rule
    if (caseTwinsClash && !res.warnings.empty())
        CHECK(contains(res.warnings[0], "unresolved conflicts") && contains(res.warnings[0], "same date.txt"));
    CHECK_EQUAL(readFile(appendPath(left,  "same date.txt")), std::string("short"));
    CHECK_EQUAL(readFile(appendPath(right, "same date.txt")), std::string("a different size"));
}


//a match with different case would be renamed on the server, to the name of an item of another type
TEST_CASE(syncServerRenameOntoCaseTwin)
{
    if (!caseTwinsClash)
        return; //links can't be copied from this server
    const auto server = getMemServer("twinRenameType");
    server->makeFile   ({"A.txt"}, "content", t0);
    server->makeSymlink({"a.txt"}, "target", t0);
    server->makeFile   ({"Data", "x"}, "x", t0);
    server->makeFile   ({"data"}, "a file", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFile(local, "a.txt",  "content", t0);
    makeFile(local, "data/x", "x", t0);
    const Tree localBefore = readTree(local);
    for (const bool serverLeft : {false, true})
        for (const SyncVariant variant : {SyncVariant::mirror, SyncVariant::twoWay})
        {
            SyncCfg cfg{.left = local, .right = "mem:twinRenameType", .handleSymlinks = SymLinkHandling::asLink, .syncVar = variant};
            if (serverLeft)
                std::swap(cfg.left, cfg.right);
            const RunResult res = runSync(cfg);
            CHECK_NO_ERRORS(res);
            //the matched items keep both names (left first), the others are named as on the server
            CHECK_TWINS_REPORTED(res, {serverLeft ? "A.txt" : "a.txt", "a.txt", serverLeft ? "Data" : "data", "data"});
            CHECK_EQUAL(res.opCount(SO_RENAME_RIGHT) + res.opCount(SO_RENAME_LEFT), 0);
            CHECK_SERVER(server, serverBefore);
            CHECK_TREES_EQUAL(readTree(local), localBefore);
        }
}


//a rename on the server creates a twin: the old name is an ordinary deletion, so the user must be told about the new one
TEST_CASE(syncServerRenameCreatesCaseTwin)
{
    for (const bool stopOnError : {false, true})
    {
        const std::string id = stopOnError ? "twinRename1" : "twinRename0";
        const auto server = getMemServer(id);
        server->makeFile({"A.txt"}, "content of A", t0);
        server->makeFile({"b.txt"}, "content of b", t0);
        server->makeFile({"c.txt"}, "old", t0);
        const Zstring local = appendPath(testDir, utfTo<Zstring>(id));
        makeFolder(local, "");
        SyncCfg cfg{.left = Zstr("mem:") + utfTo<Zstring>(id), .right = local, .syncVar = SyncVariant::twoWay};
        CHECK_NO_ERRORS(runSync(cfg));
        const Tree localBefore = readTree(local);
        CHECK_EQUAL(localBefore.size(), static_cast<size_t>(3));

        server->rename({"b.txt"}, "a.txt");
        server->makeFile({"c.txt"}, "new", t0 + TIME_STEP);
        const ServerItems serverBefore = server->list();

        cfg.stopOnError = stopOnError;
        const RunResult res = runSync(cfg);
        CHECK_NO_ERRORS(res);
        CHECK_TWINS_REPORTED(res, {"a.txt"});
        CHECK_EQUAL(res.stopped, stopOnError && caseTwinsClash);
        CHECK_SERVER(server, serverBefore);
        if (res.stopped) //before anything was changed
            CHECK_TREES_EQUAL(readTree(local), localBefore);
        else
        {
            Tree expected
            {
                {"A.txt", {Entry::Type::file, "content of A", t0}},
                {"c.txt", {Entry::Type::file, "new", t0 + TIME_STEP}},
            };
            if (!caseTwinsClash)
                expected["a.txt"] = {Entry::Type::file, "content of b", t0};
            CHECK_TREES_EQUAL(readTree(local), expected);
        }
    }
}


//a file, a symlink and a folder with names that differ only in case
TEST_CASE(syncServerCaseTwinsOfDifferentTypes)
{
    const auto server = getMemServer("twinTypes");
    server->makeFile   ({"A.txt"}, "content of A", t0);
    server->makeSymlink({"a.txt"}, "target", t0);
    server->makeFile   ({"Data", "x"}, "x", t0);
    server->makeFile   ({"data"}, "a file", t0);
    server->makeFile   ({"gone", "Item"}, "item", t0); //below a folder that is on one side only
    server->makeFile   ({"gone", "item", "y"}, "y", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local    = appendPath(testDir, "local");
    const Zstring versions = appendPath(testDir, "versions");
    makeFolder(local, "");
    makeFolder(versions, "");
    if (!caseTwinsClash)
        return; //links can't be copied from this server: nothing to compare with

    const RunResult res = runSync({.left = local, .right = "mem:twinTypes", .handleSymlinks = SymLinkHandling::asLink, .deletion = DeletionVariant::versioning, .versioningFolder = versions});
    CHECK_NO_ERRORS(res);
    CHECK_TWINS_REPORTED(res, {"A.txt", "a.txt", "Data", "data", "Item", "item"});
    CHECK_SERVER(server, serverBefore);
    CHECK(readTree(versions).empty());

    const RunResult res2 = runSync({.left = "mem:twinTypes", .right = local, .handleSymlinks = SymLinkHandling::asLink});
    CHECK_NO_ERRORS(res2);
    CHECK_TWINS_REPORTED(res2, {"A.txt", "a.txt", "Data", "data", "Item", "item"});
    CHECK_TREES_EQUAL(readTree(local), (Tree{{"gone", {Entry::Type::folder}}}));
}


//a file on one side, a folder with the same name on the other: no twins, but a change of type, synchronized as always
TEST_CASE(syncServerTypeChange)
{
    const auto server = getMemServer("typeChange");
    server->makeFile({"item", "x"}, "x", t0);
    const Zstring local = appendPath(testDir, "local");
    makeFile(local, "item", "a file", t0);
    const RunResult res = runSync({.left = "mem:typeChange", .right = local});
    CHECK_NO_ERRORS(res);
    CHECK_TWINS_REPORTED(res, {});
    CHECK_TREES_EQUAL(readTree(local), (Tree{{"item", {Entry::Type::folder}}, {"item/x", {Entry::Type::file, "x", t0}}}));
}


//names that differ in case, and one that also differs in its Unicode normal form
TEST_CASE(syncServerCaseAndUnicodeTwins)
{
    const std::string nfcLower = "caf\xc3\xa9", nfdLower = "cafe\xcc\x81", nfcUpper = "CAF\xc3\x89"; //"café", "café", "CAFÉ"
    const auto server = getMemServer("twinUnicode");
    server->makeFile({nfcLower}, "1", t0);
    server->makeFile({nfdLower}, "2", t0);
    server->makeFile({nfcUpper}, "3", t0);
    server->makeFile({"ok"},     "ok", t0);
    const ServerItems serverBefore = server->list();
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");
    for (int i = 0; i < 2; ++i)
    {
        const RunResult res = runSync({.left = "mem:twinUnicode", .right = local, .syncVar = SyncVariant::twoWay});
        CHECK_NO_ERRORS(res);
        CHECK_EQUAL(res.conflicts, caseTwinsClash ? 3 : 0); //Linux: inactive rows, as in upstream's FreeFileSync
        CHECK_EQUAL(std::any_of(res.warnings.begin(), res.warnings.end(), [&](const std::string& msg) { return contains(msg, "The name \"" + nfcUpper + "\" is used by more than one item"); }), caseTwinsClash);
        CHECK_EQUAL(readTree(local).size(), static_cast<size_t>(caseTwinsClash ? 1 : 2)); //Linux: upstream's conflict for the first two only
        CHECK_SERVER(server, serverBefore);
    }
}


//two exact pairs side by side stay matched. A local folder that can hold both: Linux; Windows: a folder with the attribute "case-sensitive"
TEST_CASE(syncServerExactPairs)
{
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");
#if defined ZEN_WIN
    if (wineLacks("case-sensitive folders (fsutil file setCaseSensitiveInfo)"))
        return;
    try { runShell("fsutil file setCaseSensitiveInfo " + escapeCommandArg(local) + " enable"); } //throw SysError
    catch (const SysError& e)
    {
        std::cout << "   SKIPPED: no case-sensitive folders on this Windows: " << utfTo<std::string>(e.toString()) << std::endl;
        return;
    }
#elif defined ZEN_MAC
    const Zstring image = appendPath(testDir, "volume.dmg");
    runShell("hdiutil create -size 20m -fs 'Case-sensitive APFS' -volname ffscasetest " + escapeCommandArg(image)); //throw SysError
    runShell("hdiutil attach -nobrowse -mountpoint " + escapeCommandArg(local) + ' ' + escapeCommandArg(image));
    ZEN_ON_SCOPE_EXIT(try { runShell("hdiutil detach -force " + escapeCommandArg(local)); } catch (const SysError& e) { reportFailure(__FILE__, __LINE__, utfTo<std::string>(e.toString())); });
#endif
    const Zstring base = appendPath(local, "base");
    const auto server = getMemServer("exactPairs");
    for (const std::string folder : {"Docs", "docs"})
    {
        server->makeFile({folder, "file.txt"}, "in " + folder, t0);
        server->makeFile({folder + ".txt"}, "file " + folder, t0);
        makeFile(base, folder + "/file.txt", "in " + folder, t0);
        makeFile(base, folder + ".txt", "file " + folder, t0);
    }
    const SyncCfg cfg{.left = "mem:exactPairs", .right = base, .syncVar = SyncVariant::twoWay};
    CHECK(compareOnly(cfg).allEqual);
    CHECK_NO_ERRORS(runSync(cfg));

    server->makeFile({"docs", "file.txt"}, "changed", t0 + TIME_STEP);
    const RunResult res = runSync(cfg);
    CHECK_NO_ERRORS(res);
    CHECK_TWINS_REPORTED(res, {});
    CHECK_EQUAL(res.plan.size(), static_cast<size_t>(1));
    CHECK_EQUAL(readFile(itemPath(base, "docs/file.txt")), std::string("changed"));
    CHECK_EQUAL(readFile(itemPath(base, "Docs/file.txt")), std::string("in Docs"));
    CHECK(compareOnly(cfg).allEqual);
}


TEST_CASE(syncServerCaseRename) //a single name with different case is no conflict: the item is renamed, as always
{
    const auto server = getMemServer("caseRename");
    server->makeFile({"Docs", "File.txt"}, "x", t0);
    const Zstring local = appendPath(testDir, "local");
    makeFile(local, "docs/file.txt", "x", t0);
    const RunResult res = runSync({.left = "mem:caseRename", .right = local});
    CHECK_NO_ERRORS(res);
    CHECK_EQUAL(res.opCount(SO_RENAME_RIGHT), 2);
}


TEST_CASE(syncServerToServerCaseTwins) //no local folder: both are case-sensitive, on every platform
{
    const auto server = getMemServer("twinA");
    server->makeFile({"Docs", "1.txt"}, "1", t0);
    server->makeFile({"docs", "2.txt"}, "2", t0);
    getMemServer("twinB");
    CHECK_NO_ERRORS(runSync({.left = "mem:twinA", .right = "mem:twinB"}));
    CHECK_SERVER(getMemServer("twinB"), server->list());
}


#ifdef ZEN_WIN
namespace
{
bool anyContains(const std::vector<std::string>& messages, const std::string& text)
{
    return std::any_of(messages.begin(), messages.end(), [&](const std::string& msg) { return contains(msg, text); });
}

bool streamExists(const Zstring& path) { return ::GetFileAttributesW(toWinApiPath(path).c_str()) != INVALID_FILE_ATTRIBUTES; }

//valid names on a server; for NTFS: the file "report.txt" itself, a stream of "a", and the folder "docs" itself
void addStreamNames(MemServer& server)
{
    server.makeFile({"report.txt"},                         "the report", t0);
    server.makeFile({"report.txt::$DATA"},                  "not the report", t0);
    server.makeFile({"a"},                                  "content of a", t0);
    server.makeFile({"a:b"},                                "content of a:b", t0);
    server.makeFile({"docs", "x.txt"},                      "x in docs", t0);
    server.makeFile({"docs::$INDEX_ALLOCATION", "x.txt"},   "another x", t0);
}
const Tree harmlessTree //the local counterpart of those that are not special
{
    {"report.txt",  {Entry::Type::file, "the report", t0}},
    {"a",           {Entry::Type::file, "content of a", t0}},
    {"docs",        {Entry::Type::folder}},
    {"docs/x.txt",  {Entry::Type::file, "x in docs", t0}},
};
}


//why the tests below matter: what these names mean for NTFS
TEST_CASE(winNtfsStreamNames)
{
    if (wineLacks("alternate data streams"))
        return;
    auto toWin = [&](const Zstring& relPath) { return toWinApiPath(testDir + Zstr('\\') + relPath); };

    writeFile(appendPath(testDir, "x.txt"), "x");
    CHECK(::DeleteFileW(toWin("x.txt::$DATA").c_str()));
    CHECK(!pathExists(appendPath(testDir, "x.txt"))); //the file is gone

    writeFile(appendPath(testDir, "a"), "a");
    const HANDLE hStream = ::CreateFileW(toWin("a:b").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
    CHECK(hStream != INVALID_HANDLE_VALUE);
    ::CloseHandle(hStream);
    CHECK_EQUAL(readTree(testDir).size(), static_cast<size_t>(1)); //no new item
    CHECK(::DeleteFileW(toWin("a:b").c_str()));
    CHECK_EQUAL(readFile(appendPath(testDir, "a")), std::string("a")); //only the stream is gone

    makeFile(testDir, "docs/x.txt", "x", t0);
    CHECK(::DeleteFileW(toWin("docs::$INDEX_ALLOCATION\\x.txt").c_str()));
    CHECK(!pathExists(itemPath(testDir, "docs/x.txt")));
}


//mirror to the server: its items are deleted, with a copy in a local versioning folder
TEST_CASE(syncWinServerStreamNamesVersioning)
{
    const auto server = getMemServer("streams1");
    addStreamNames(*server);
    const Zstring local    = appendPath(testDir, "local");
    const Zstring versions = appendPath(testDir, "versions");
    makeFolder(local, "");
    makeFolder(versions, "");

    const SyncCfg cfg{.left = local, .right = "mem:streams1", .deletion = DeletionVariant::versioning, .versioningFolder = versions};
    for (int i = 0; i < 2; ++i)
    {
        const RunResult res = runSync(cfg);
        CHECK(anyContains(res.errors, "report.txt::$DATA"));
        CHECK(anyContains(res.errors, "a:b"));
        CHECK(anyContains(res.errors, "docs::$INDEX_ALLOCATION"));

        CHECK_TREES_EQUAL(readTree(versions), harmlessTree); //the saved versions are not touched
        CHECK(!streamExists(appendPath(versions, "a:b")));
        const std::map<std::string, std::string> expected //not deleted, because they could not be saved
        {
            {"a:b", "content of a:b"},
            {"docs::$INDEX_ALLOCATION", "<folder>"},
            {"docs::$INDEX_ALLOCATION|x.txt", "another x"},
            {"report.txt::$DATA", "not the report"},
        };
        CHECK(server->list() == expected);
        if (server->list() != expected)
            std::cerr << res.toString();
    }
}


//from the server to a local folder: create, overwrite, delete, move
TEST_CASE(syncWinServerStreamNamesToLocal)
{
    const auto server = getMemServer("streams2");
    addStreamNames(*server);
    server->makeFile({"move me.txt"}, "moved later", t0);
    const Zstring local = appendPath(testDir, "local");
    makeFolder(local, "");
    Tree expected = harmlessTree;
    expected["move me.txt"] = {Entry::Type::file, "moved later", t0};

    const SyncCfg cfg{.left = "mem:streams2", .right = local, .syncVar = SyncVariant::twoWay};
    for (int i = 0; i < 2; ++i) //without and with database
    {
        const RunResult res = runSync(cfg);
        for (const char* name : {"report.txt::$DATA", "a:b", "docs::$INDEX_ALLOCATION"})
            CHECK(anyContains(res.errors, name));
        CHECK_TREES_EQUAL(readTree(local), expected);
        CHECK(!streamExists(appendPath(local, "a:b")));
        CHECK_EQUAL(server->list().size(), static_cast<size_t>(9)); //nothing deleted there
    }

    //changed and moved on the server, deleted locally
    server->makeFile({"report.txt::$DATA"}, "still not the report", t0 + TIME_STEP);
    server->rename({"move me.txt"}, "a:moved");
    std::filesystem::remove(toPath(itemPath(local, "report.txt")));
    expected.erase("report.txt");
    {
        const RunResult res = runSync(cfg);
        CHECK(anyContains(res.errors, "a:moved"));
        const auto serverItems = server->list();
        CHECK(!serverItems.contains("report.txt"));       //deleted as usual,
        CHECK(serverItems.contains("report.txt::$DATA")); //the other one is not
        CHECK(serverItems.contains("a:moved"));
        CHECK(!pathExists(appendPath(local, "report.txt")));
        CHECK(!streamExists(appendPath(local, "a:moved")));
        CHECK_EQUAL(readFile(appendPath(local, "a")), std::string("content of a"));
        CHECK_EQUAL(readFile(itemPath(local, "docs/x.txt")), std::string("x in docs"));
    }

    //mirror: the local file is older than the server's one
    makeFile(local, "a", "local version", t0 - TIME_STEP);
    const RunResult res = runSync({.left = "mem:streams2", .right = local, .syncVar = SyncVariant::mirror});
    CHECK(anyContains(res.errors, "a:b"));
    CHECK_EQUAL(readFile(appendPath(local, "a")), std::string("content of a"));
    CHECK(!streamExists(appendPath(local, "a:b")));
}


//names that are paths on Windows: neither side may be touched outside the two folders
TEST_CASE(syncWinServerPathNames)
{
    const std::string evilName = "..\\..\\outside.txt"; //<base>\sub\..\..\outside.txt: next to the base folder, on both sides
    for (const SyncVariant variant : {SyncVariant::twoWay, SyncVariant::mirror})
        for (const bool toServer : {false, true})
            for (const DeletionVariant deletion : {DeletionVariant::permanent, DeletionVariant::versioning})
            {
                const std::string id = "paths" + std::to_string(static_cast<int>(variant)) + std::to_string(toServer) + std::to_string(static_cast<int>(deletion));
                const auto server = getMemServer(id);
                server->makeFile({"outside.txt"},             "outside on the server", t0);
                server->makeFile({"base", "file.txt"},        "file", t0);
                server->makeFile({"base", "sub", "ok.txt"},   "ok", t0);
                server->makeFile({"base", "sub", evilName},   "evil", t0 + TIME_STEP);
                server->makeFile({"base", "x\\y.txt"},        "evil", t0 + TIME_STEP);
                const Zstring root  = appendPath(testDir, utfTo<Zstring>(id));
                const Zstring local = appendPath(root, "local");
                makeFile(root,  "outside.txt", "outside locally", t0);
                makeFile(local, "x/y.txt",     "in the folder x", t0);

                const Zstring serverPath = Zstr("mem:") + utfTo<Zstring>(id) + Zstr("/base");
                SyncCfg cfg{.left = serverPath, .right = local, .syncVar = variant, .deletion = deletion, .versioningFolder = appendPath(root, "versions"), .autoRetryCount = 2};
                if (toServer)
                    std::swap(cfg.left, cfg.right);
                makeFolder(root, "versions");

                //a refused name is a permanent error: no automatic retry when it is listed (deleting a folder with such an item fails, and is retried)
                const RunResult resCompare = compareOnly(cfg);
                CHECK_EQUAL(resCompare.errors .size(), static_cast<size_t>(2));
                CHECK_EQUAL(resCompare.retries.size(), static_cast<size_t>(0));

                for (int i = 0; i < 2; ++i)
                {
                    const RunResult res = runSync(cfg);
                    CHECK(anyContains(res.errors, "outside.txt"));
                    CHECK(anyContains(res.errors, "x\\y.txt"));

                    const auto serverItems = server->list();
                    CHECK_EQUAL(serverItems.at("outside.txt"), std::string("outside on the server"));
                    CHECK_EQUAL(serverItems.at("base|sub|" + evilName), std::string("evil"));
                    CHECK_EQUAL(serverItems.at("base|x\\y.txt"), std::string("evil"));
                    CHECK_EQUAL(readFile(appendPath(root, "outside.txt")), std::string("outside locally"));
                }
            }
}
#endif
