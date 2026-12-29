// The two-way database (.sync.ffs_db) of another platform: the same folder pair, e.g. on a network share, synchronized by Linux first
// and by Windows or macOS later

#include <zen/base64.h>
#include "sync_test.h"

using namespace zen;
using namespace fff;
using namespace zentest;
using namespace synctest;


namespace
{
constexpr time_t t0 = 1'700'000'000; //fixed: the databases below have it

//the folder pair the databases below were written for: in sync. Names: Unicode, sub folders
const Tree dbTree
{
    {"gone left.txt",     {Entry::Type::file, "gone left", t0}},
    {"keep.txt",          {Entry::Type::file, "keep", t0}},
    {"sub",               {Entry::Type::folder}},
    {"sub/changed.txt",   {Entry::Type::file, "old version", t0}},
    {"sub/Données.txt",   {Entry::Type::file, "accents", t0}},
    {"sub/gone right",    {Entry::Type::file, "gone right", t0}},
};

struct Database
{
    const char* platform;
    const char* left; //base64
    const char* right;
};
//made with SYNC_TEST_PRINT_DB=1 (see below)
const std::vector<Database> databases
{
    {
        "Linux",
        "RnJlZUZpbGVTeW5jAAsAAAABAAAAEAAAADCqjAbPE0hPV+j/HOUG1poBeQAAAAYAAABBAAAAPwAAAAAAAAB4XstOTS3QK6koYUjPz0tVyElNKwHzikuTICJFmekZJQwu+Xl5h1emFoPl"
        "kjMS89JTU8BsAOI8FyAYAAAAUAAAAAAAAAB4XmP4GJzKAAJUogG/KhCbLgAAAFAAAAAAAAAAeF6btteDAQRdsWBq",
        "RnJlZUZpbGVTeW5jAAsAAAABAAAAEAAAADCqjAbPE0hPV+j/HOUG1poAeQAAAAYAAAAWQOmpUHo+lJ4FpRdD6RlQehGUngmlF0JpAL8MEE4eAAAAKAAAAAAAAAB4XmNhgABOKM0Fpdmh"
        "NDeUBgADoAAqGgAAABgAAAAAAAAAeF5jYoAARiBmhrJBAAAAfAAHEwAAABQAAAAAAAAAeF5jYMAEAAAUAAHxU73X",
    },
    {
        "Windows",
        "RnJlZUZpbGVTeW5jAAsAAAABAAAAEAAAALb8kRHluFOpnOIHOYmw/vkBggAAAAYAAABBAAAAPwAAAAAAAAB4XstOTS3QK6koYUjPz0tVyElNKwHzikuTICJFmekZJQwu+Xl5h1emFoPl"
        "kjMS89JTU8BsAOI8FyAYAAAAUAAAAAAAAAB4XmP4GJzKAAJUogG/KhCbQQAAAFAAAAAAAAAAeF6bNZkBCGQZtoBpIYaZYFqQhVVU",
        "RnJlZUZpbGVTeW5jAAsAAAABAAAAEAAAALb8kRHluFOpnOIHOYmw/vkAgwAAAAYAAACGYTOYFmVYBqbFGLaDaW6GOWBammEbmOZjWACm1Ri2gml+BgA5Tg08HgAAACgAAAAAAAAAeF5j"
        "YYAATijNBaXZoTQ3lAYAA6AAKhoAAAAYAAAAAAAAAHheY2KAAEYgZoayQQAAAHwABxMAAAAUAAAAAAAAAHheY2DABAAAFAABoYbOwA==",
    },
};
}


TEST_CASE(syncDatabaseOfOtherPlatforms)
{
    if (const char* printDb = std::getenv("SYNC_TEST_PRINT_DB"); printDb && std::string(printDb) == "1") //print the databases this platform writes
    {
        const SyncCfg cfg{.left = appendPath(testDir, "left"), .right = appendPath(testDir, "right"), .syncVar = SyncVariant::twoWay};
        makeTree(cfg.left, dbTree);
        makeFolder(cfg.right, "");
        CHECK_NO_ERRORS(runSync(cfg));
        for (const Zstring& root : {cfg.left, cfg.right})
            std::cout << "DB: " << stringEncodeBase64(readFile(appendPath(root, ".sync.ffs_db"))) << std::endl;
    }

    for (const Database& db : databases)
    {
        std::cout << "   database written on " << db.platform << std::endl;
        const Zstring left  = appendPath(testDir, Zstring(db.platform) + "-left");
        const Zstring right = appendPath(testDir, Zstring(db.platform) + "-right");
        makeTree(left,  dbTree);
        makeTree(right, dbTree);
        writeFile(appendPath(left,  ".sync.ffs_db"), stringDecodeBase64(db.left));
        writeFile(appendPath(right, ".sync.ffs_db"), stringDecodeBase64(db.right));
        const SyncCfg cfg{.left = left, .right = right, .syncVar = SyncVariant::twoWay};
        CHECK(compareOnly(cfg).allEqual);

        //without the database: the deleted items would be created again. The file IDs in it are those of another file system: ignored
        std::filesystem::remove(toPath(itemPath(left,  "gone left.txt")));
        std::filesystem::remove(toPath(itemPath(right, "sub/gone right")));
        makeFile(right, "sub/changed.txt", "new version", t0 + TIME_STEP);

        const RunResult res = runSync(cfg);
        CHECK_NO_ERRORS(res);
        CHECK(res.warnings.empty());
        CHECK_EQUAL(res.conflicts, 0);
        CHECK_EQUAL(res.opCount(SO_DELETE_RIGHT),   1);
        CHECK_EQUAL(res.opCount(SO_DELETE_LEFT),    1);
        CHECK_EQUAL(res.opCount(SO_OVERWRITE_LEFT), 1);
        if (res.plan.size() != 3 || !res.warnings.empty())
            std::cerr << res.toString();

        const Tree expected
        {
            {"keep.txt",          {Entry::Type::file, "keep", t0}},
            {"sub",               {Entry::Type::folder}},
            {"sub/changed.txt",   {Entry::Type::file, "new version", t0 + TIME_STEP}},
            {"sub/Données.txt",   {Entry::Type::file, "accents", t0}},
        };
        CHECK_TREES_EQUAL(readTree(left),  expected);
        CHECK_TREES_EQUAL(readTree(right), expected);
        CHECK(compareOnly(cfg).allEqual); //with the database just written
    }
}
