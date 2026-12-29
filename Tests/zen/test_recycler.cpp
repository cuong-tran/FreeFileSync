// zen/recycler.h
//
// Linux: run.sh points HOME and XDG_DATA_HOME into its temporary folder, so a successful move ends up in a trash folder there
// instead of the user's real recycle bin.
// macOS, Windows: the trash can't be redirected (macOS: ~/.Trash, or <volume>/.Trashes/<uid>), so the test
// moves its items through impl::moveToRecycleBinGetTrashPath() (what moveToRecycleBin() calls) and deletes them from the trash
// by the path it returns (Windows: C:\$Recycle.Bin\<user SID>\$R<id>, with the item's old path in $I<id>); nothing else in the trash is touched. The names are unique to the run ("zen_test <number> ..."), and
// the expected trash paths are noted first (noteTrashPath), so that a cancelled run's leftovers can be found by the CI cleanup.

#include <random>
#include <zen/recycler.h>
#include <zen/file_access.h>
#include "test.h"

using namespace zen;
using namespace zentest;


SANDBOX_TEST_CASE(recycler)
{
    if (wineLacks("the recycle bin (IFileOperation)"))
        return;

    const Zstring prefix = Zstr("zen_test ") + numberTo<Zstring>(std::random_device()()) + Zstr(' ');
    const Zstring filePath = appendPath(testDir, prefix + Zstr("to recycle.txt"));
    writeFile(filePath, "recycle me");

    const Zstring dirPath = appendPath(testDir, prefix + Zstr("folder to recycle"));
    std::filesystem::create_directories(toPath(appendPath(dirPath, "sub")));
    writeFile(appendPath(dirPath, nativeRelPath("sub/file")), "x");

    for (const Zstring& itemPath : {filePath, dirPath})
        try
        {
#if defined ZEN_MAC || defined ZEN_WIN
#ifdef ZEN_MAC
            //the home folder's trash (run.sh passes the real home: HOME points into the sandbox); another volume's is noted below
            if (const char* realHome = std::getenv("ZEN_TEST_REAL_HOME"); realHome && *realHome)
                noteTrashPath(appendPath(appendPath(Zstring(realHome), Zstr(".Trash")), getItemName(itemPath)));
#endif
            const Zstring trashPath = impl::moveToRecycleBinGetTrashPath(itemPath); //throw FileError, RecycleBinUnavailable
            if (!trashPath.empty())
                noteTrashPath(trashPath);
            CHECK(!pathExists(itemPath)); //moved: gone from its folder
            CHECK(!trashPath.empty() && pathExists(trashPath));
            if (!trashPath.empty() && pathExists(trashPath))
            {
                if (itemPath == filePath)
                {
                    CHECK_EQUAL(readFile(trashPath), std::string("recycle me")); //the same item
                    removeFilePlain(trashPath); //throw FileError
                }
                else
                {
                    CHECK(pathExists(appendPath(trashPath, nativeRelPath("sub/file"))));
                    removeDirectoryPlainRecursion(trashPath); //throw FileError
                }
                CHECK(!pathExists(trashPath));
#ifdef ZEN_WIN
                removeTrashInfo(trashPath);
#endif
            }
#else
            moveToRecycleBin(itemPath); //throw FileError, RecycleBinUnavailable
            CHECK(!pathExists(itemPath)); //moved: gone from its folder
#endif
        }
        catch (const RecycleBinUnavailable& e)
        {
            //no recycle bin (e.g. some CI machines): reported as RecycleBinUnavailable, the item stays where it is
            std::cout << "   recycle bin not available: " << utfTo<std::string>(e.toString()) << std::endl;
            CHECK(pathExists(itemPath));
            CHECK(!e.toString().empty());
        }
        catch (const FileError& e) //any other error is a failure
        {
            reportFailure(__FILE__, __LINE__, "moveToRecycleBin: " + utfTo<std::string>(e.toString()));
        }

    //"fails if item is not existing (anymore)"
    CHECK_THROWS_NOT(FileError, RecycleBinUnavailable, moveToRecycleBin(appendPath(testDir, "missing")));
}
