// A case-sensitive server on one side (memory_fs.h), a local folder on the other

#include <zen/build_info.h>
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
        if (caseTwinsClash)
            CHECK(!res.allEqual); //shown as conflict: "The name "Docs" is used by more than one item in the folder."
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
        CHECK_NO_ERRORS(runSync({.left = "mem:twinSameFile", .right = local, .syncVar = SyncVariant::twoWay}));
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
        CHECK_NO_ERRORS(runSync({.left = "mem:twinMatched", .right = local, .syncVar = variant}));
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
            CHECK_NO_ERRORS(runSync(cfg));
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
        CHECK_NO_ERRORS(runSync({.left = local, .right = "mem:twinFiles", .deletion = DeletionVariant::versioning, .versioningFolder = versions}));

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
        CHECK_EQUAL(readTree(local).size(), static_cast<size_t>(caseTwinsClash ? 2 : 8)); //"new", "new/ok.txt"
        CHECK_EQUAL(readFile(itemPath(local, "new/ok.txt")), std::string("ok"));
        CHECK_SERVER(server, serverBefore);
    }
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
